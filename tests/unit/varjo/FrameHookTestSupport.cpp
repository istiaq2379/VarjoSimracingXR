#include "FrameHookTestSupport.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <new>
#include <random>
#include <thread>

namespace srxr_test
{
namespace
{
std::atomic<bool> g_counting{false};
std::atomic<uint64_t> g_allocations{0};
std::thread::id g_countingThread;  // written before g_counting is set, read after it is seen set
std::atomic<bool> g_failArmed{false};
std::thread::id g_failThread;  // written before g_failArmed is set

void countAllocation()
{
    if (g_counting.load(std::memory_order_acquire) && std::this_thread::get_id() == g_countingThread) {
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    }
}

void* allocate(std::size_t size)
{
    if (g_failArmed.load(std::memory_order_acquire) && std::this_thread::get_id() == g_failThread) {
        g_failArmed.store(false, std::memory_order_release);
        return nullptr;
    }
    countAllocation();
    return std::malloc(size == 0 ? 1 : size);
}
}  // namespace

TempDir::TempDir()
{
    // ctest runs each test in its own process, possibly in parallel: a random part keeps names apart.
    static std::atomic<uint64_t> counter{0};
    std::random_device random;
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    m_path = std::filesystem::temp_directory_path() / "srxr-unit" /
             ("t" + std::to_string(ticks) + "-" + std::to_string(random()) + "-" + std::to_string(counter.fetch_add(1)));
    std::filesystem::create_directories(m_path);
}

TempDir::~TempDir()
{
    std::error_code ignored;
    std::filesystem::remove_all(m_path, ignored);
}

void writeTextFile(const std::filesystem::path& file, const std::string& text)
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

std::vector<std::string> readLines(const std::filesystem::path& file)
{
    std::vector<std::string> lines;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

std::vector<std::string> linesContaining(const std::vector<std::string>& lines, const std::string& marker)
{
    std::vector<std::string> found;
    for (const std::string& line : lines) {
        if (line.find(marker) != std::string::npos) found.push_back(line);
    }
    return found;
}

void startCountingAllocations()
{
    g_allocations.store(0, std::memory_order_relaxed);
    g_countingThread = std::this_thread::get_id();
    g_counting.store(true, std::memory_order_release);
}

void failNextAllocationOnThisThread()
{
    g_failThread = std::this_thread::get_id();
    g_failArmed.store(true, std::memory_order_release);
}

bool cancelAllocationFailure() { return g_failArmed.exchange(false, std::memory_order_acq_rel); }

uint64_t stopCountingAllocations()
{
    g_counting.store(false, std::memory_order_release);
    return g_allocations.load(std::memory_order_relaxed);
}
}  // namespace srxr_test

// Global replacements so allocations can be counted. They behave like the defaults.
void* operator new(std::size_t size)
{
    if (void* p = srxr_test::allocate(size)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size)
{
    if (void* p = srxr_test::allocate(size)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return srxr_test::allocate(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return srxr_test::allocate(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }

namespace srxr_test
{
void FakeMaskFile::write(const std::string& newText, int64_t modified)
{
    std::lock_guard<std::mutex> lock(mutex);
    text = newText;
    stamp = srxr::MaskFileStamp{modified, static_cast<uint64_t>(newText.size())};
}

void FakeMaskFile::remove()
{
    std::lock_guard<std::mutex> lock(mutex);
    text.reset();
    stamp.reset();
}

int FakeMaskFile::reads()
{
    std::lock_guard<std::mutex> lock(mutex);
    return readCalls;
}

int FakeMaskFile::stats()
{
    std::lock_guard<std::mutex> lock(mutex);
    return statCalls;
}

srxr::MaskSettingsFile fakeMaskSettingsFile(const std::shared_ptr<FakeMaskFile>& file)
{
    srxr::MaskSettingsFile f;
    f.pathForLog = "fake/test-mask.cfg";
    f.stat = [file]() -> std::optional<srxr::MaskFileStamp> {
        std::lock_guard<std::mutex> lock(file->mutex);
        ++file->statCalls;
        if (!file->statQueue.empty()) {
            const std::optional<srxr::MaskFileStamp> next = file->statQueue.front();
            file->statQueue.erase(file->statQueue.begin());
            return next;
        }
        return file->stamp;
    };
    f.read = [file]() -> std::optional<std::string> {
        std::lock_guard<std::mutex> lock(file->mutex);
        ++file->readCalls;
        if (file->failReads > 0) {
            --file->failReads;
            return std::nullopt;
        }
        return file->text;
    };
    f.env = [file](const char* name) -> std::optional<std::string> {
        std::lock_guard<std::mutex> lock(file->mutex);
        ++file->envCalls;
        const auto it = file->env.find(name);
        if (it == file->env.end()) return std::nullopt;
        return it->second;
    };
    return f;
}
void FakeRigFile::write(const std::string& newText, int64_t modified)
{
    std::lock_guard<std::mutex> lock(mutex);
    text = newText;
    stamp = srxr::MaskFileStamp{modified, static_cast<uint64_t>(newText.size())};
}

void FakeRigFile::remove()
{
    std::lock_guard<std::mutex> lock(mutex);
    text.reset();
    stamp.reset();
}

void FakeRigFile::failReads(int64_t modified)
{
    std::lock_guard<std::mutex> lock(mutex);
    text.reset();
    stamp = srxr::MaskFileStamp{modified, 1};
}

int FakeRigFile::reads()
{
    std::lock_guard<std::mutex> lock(mutex);
    return readCalls;
}

int FakeRigFile::stats()
{
    std::lock_guard<std::mutex> lock(mutex);
    return statCalls;
}

std::filesystem::path fakeRigFolder()
{
#ifdef _WIN32
    return std::filesystem::path(L"C:\\Users\\ut\\AppData\\Local\\SimRacingXR\\config");
#else
    return std::filesystem::path("/Users/ut/AppData/Local/SimRacingXR/config");
#endif
}

srxr::RigMaskSource fakeRigMaskSource(const std::shared_ptr<FakeRigFile>& file)
{
    srxr::RigMaskSource source;
    source.available = true;
    source.folder = fakeRigFolder();
    source.pathForLog = "fake/rig.json";
    source.read = [file](const std::filesystem::path& path) {
        std::lock_guard<std::mutex> lock(file->mutex);
        ++file->readCalls;
        file->lastReadPath = path;
        srxr::config::FileRead r;
        if (!file->stamp) {
            r.status = srxr::config::FileRead::Status::Missing;
        } else if (!file->text) {
            r.status = srxr::config::FileRead::Status::Failed;
            r.error = "UT fake rig.json can't be read";
        } else {
            r.status = srxr::config::FileRead::Status::Ok;
            r.text = *file->text;
        }
        return r;
    };
    source.stat = [file]() -> std::optional<srxr::MaskFileStamp> {
        std::lock_guard<std::mutex> lock(file->mutex);
        ++file->statCalls;
        if (!file->statQueue.empty()) {
            const std::optional<srxr::MaskFileStamp> next = file->statQueue.front();
            file->statQueue.erase(file->statQueue.begin());
            return next;
        }
        return file->stamp;
    };
    return source;
}
}  // namespace srxr_test
