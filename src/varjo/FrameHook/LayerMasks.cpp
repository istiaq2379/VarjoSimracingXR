#include "LayerMasks.h"

#include "MaskRenderer.h"

#include "MaskMath.h"
#include "MaskSettings.h"

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <optional>

namespace srxr
{
namespace
{
std::string format(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

std::string format(const char* fmt, ...)
{
    char text[320];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    return text;
}

detection::MeshSize shellSize(const LayerMask& mask)
{
    if (std::holds_alternative<detection::Box>(mask.primitive)) {
        return detection::boxMeshSize();
    }
    if (std::holds_alternative<detection::Cylinder>(mask.primitive)) {
        return detection::cylinderMeshSize(mask.radialSegments);
    }
    return detection::torusMeshSize(mask.majorSegments, mask.minorSegments);
}

bool primitiveValid(const MaskPrimitive& primitive)
{
    return std::visit([](const auto& p) { return detection::isValid(p); }, primitive);
}

// The primitive grown by marginM, or nullopt when MaskGeometry refuses.
std::optional<MaskPrimitive> inflated(const MaskPrimitive& primitive, float marginM)
{
    return std::visit(
        [marginM](const auto& p) -> std::optional<MaskPrimitive> {
            auto grown = detection::inflate(p, marginM);
            if (!grown) {
                return std::nullopt;
            }
            return MaskPrimitive{*grown};
        },
        primitive);
}

bool appendShell(detection::Mesh& mesh, const LayerMask& mask, const MaskPrimitive& shell)
{
    if (const auto* box = std::get_if<detection::Box>(&shell)) {
        return detection::appendBox(mesh, *box);
    }
    if (const auto* cylinder = std::get_if<detection::Cylinder>(&shell)) {
        return detection::appendCylinder(mesh, *cylinder, mask.radialSegments);
    }
    return detection::appendTorus(mesh, std::get<detection::Torus>(shell), mask.majorSegments, mask.minorSegments);
}

// The sizes of the core shell, for the log.
std::string describeShape(const MaskPrimitive& primitive)
{
    if (const auto* box = std::get_if<detection::Box>(&primitive)) {
        return format("box half extents %.3f, %.3f, %.3f m at %.3f, %.3f, %.3f m", box->halfExtents.x, box->halfExtents.y, box->halfExtents.z,
            box->pose.position.x, box->pose.position.y, box->pose.position.z);
    }
    if (const auto* cylinder = std::get_if<detection::Cylinder>(&primitive)) {
        return format("cylinder radius %.3f m half height %.3f m at %.3f, %.3f, %.3f m", cylinder->radius, cylinder->halfHeight,
            cylinder->pose.position.x, cylinder->pose.position.y, cylinder->pose.position.z);
    }
    const auto& torus = std::get<detection::Torus>(primitive);
    return format("torus major radius %.3f m minor radius %.3f m at %.3f, %.3f, %.3f m", torus.majorRadius, torus.minorRadius, torus.pose.position.x,
        torus.pose.position.y, torus.pose.position.z);
}

// Why the mask's own values can't be drawn, or nullptr when they can.
const char* badValue(const LayerMask& mask)
{
    if (!primitiveValid(mask.primitive)) {
        return "the primitive is not valid (pose not finite, a size not > 0, or a torus minor radius not below its major radius)";
    }
    if (!std::isfinite(mask.marginM)) {
        return "margin is not finite";
    }
    if (!std::isfinite(mask.softM) || mask.softM < 0.0f) {
        return "soft edge width is not a finite number >= 0";
    }
    if (mask.softM > 0.0f && mask.softSteps == 0) {
        return "a soft edge needs at least one step";
    }
    if (!std::isfinite(mask.realWorld) || mask.realWorld < 0.0f || mask.realWorld > 1.0f) {
        return "real_world is not in 0..1";
    }
    const detection::MeshSize size = shellSize(mask);
    if (size.vertices == 0 || size.indices == 0) {
        return "a segment count is below the minimum (3)";
    }
    return nullptr;
}
}  // namespace

const char* shapeName(const MaskPrimitive& primitive)
{
    if (std::holds_alternative<detection::Box>(primitive)) {
        return "box";
    }
    if (std::holds_alternative<detection::Cylinder>(primitive)) {
        return "cylinder";
    }
    return "torus";
}

bool buildMaskMesh(const std::vector<LayerMask>& masks, const MaskMeshLimits& limits, detection::Mesh& mesh, std::vector<float>& alphas,
    MaskMeshReport& report)
{
    mesh.clear();
    alphas.clear();
    report = MaskMeshReport{};

    // Pass 1: which masks go in, and how much room they take.
    std::vector<uint32_t> rings(masks.size(), 0);
    std::vector<bool> accepted(masks.size(), false);
    std::vector<bool> skipped(masks.size(), false);
    std::vector<std::string> refusedWhy(masks.size());
    uint64_t totalVertices = 0;
    uint64_t totalIndices = 0;
    for (std::size_t k = 0; k < masks.size(); ++k) {
        const LayerMask& mask = masks[k];
        if (const char* why = badValue(mask)) {
            refusedWhy[k] = why;
            continue;
        }
        if (mask.realWorld == 0.0f) {
            // Every shell would write alpha 1: the MIN blend leaves the image as it is, so
            // the mask would cost vertices and GPU time and show nothing.
            skipped[k] = true;
            continue;
        }
        const uint32_t ringCount = mask.softM > 0.0f ? mask.softSteps : 0;
        const detection::MeshSize shell = shellSize(mask);
        const uint64_t shells = 1ull + ringCount;
        const uint64_t vertices = shells * shell.vertices;
        const uint64_t indices = shells * shell.indices;
        if (totalVertices + vertices > limits.maxVertices || totalIndices + indices > limits.maxIndices) {
            refusedWhy[k] = format("it needs %llu vertices and %llu indices (%llu shells), the mesh has room for %llu and %llu of the cap %zu and %zu",
                static_cast<unsigned long long>(vertices), static_cast<unsigned long long>(indices), static_cast<unsigned long long>(shells),
                static_cast<unsigned long long>(limits.maxVertices - totalVertices), static_cast<unsigned long long>(limits.maxIndices - totalIndices),
                limits.maxVertices, limits.maxIndices);
            continue;
        }
        // Every shell must inflate: the core by the margin, each ring by margin + its share of the soft width.
        bool inflates = inflated(mask.primitive, mask.marginM).has_value();
        for (uint32_t i = 1; inflates && i <= ringCount; ++i) {
            const float grow = mask.marginM + mask.softM * static_cast<float>(i) / static_cast<float>(ringCount);
            inflates = inflated(mask.primitive, grow).has_value();
        }
        if (!inflates) {
            refusedWhy[k] = format("MaskGeometry refuses to inflate it by the margin %.4f m plus soft edge %.4f m (a size would reach 0, or a torus tube its axis)",
                mask.marginM, mask.softM);
            continue;
        }
        accepted[k] = true;
        rings[k] = ringCount;
        totalVertices += vertices;
        totalIndices += indices;
    }

    // Pass 2: the mesh, reserved once. The soft rings' indices are set aside and appended
    // after every core shell's, so the renderer draws the cores (both faces) and the rings
    // (front faces only) as two index ranges (MaskSessionDesc::coreIndexCount).
    detection::reserve(mesh, {static_cast<std::size_t>(totalVertices), static_cast<std::size_t>(totalIndices)});
    alphas.reserve(static_cast<std::size_t>(totalVertices));
    std::vector<uint32_t> ringIndices;
    ringIndices.reserve(static_cast<std::size_t>(totalIndices));
    for (std::size_t k = 0; k < masks.size(); ++k) {
        const LayerMask& mask = masks[k];
        const unsigned number = static_cast<unsigned>(k + 1);
        if (skipped[k]) {
            ++report.skipped;
            report.lines.push_back(format("Mask %u '%s' (%s) skipped: real_world is 0, so it would show no real world", number, mask.name.c_str(),
                shapeName(mask.primitive)));
            continue;
        }
        if (!accepted[k]) {
            ++report.refused;
            report.lines.push_back(format("Mask %u '%s' (%s) refused: %s", number, mask.name.c_str(), shapeName(mask.primitive), refusedWhy[k].c_str()));
            continue;
        }
        const std::size_t firstVertex = mesh.positions.size();
        const std::size_t firstIndex = mesh.indices.size();
        const std::size_t firstRingIndex = ringIndices.size();
        const float a0 = 1.0f - mask.realWorld;
        bool appended = true;
        for (uint32_t i = 0; appended && i <= rings[k]; ++i) {
            const float grow = i == 0 ? mask.marginM : mask.marginM + mask.softM * static_cast<float>(i) / static_cast<float>(rings[k]);
            const float alpha = a0 + (1.0f - a0) * static_cast<float>(i) / static_cast<float>(rings[k] + 1);
            const std::optional<MaskPrimitive> shell = inflated(mask.primitive, grow);
            const std::size_t shellFirstIndex = mesh.indices.size();
            appended = shell.has_value() && appendShell(mesh, mask, *shell);
            alphas.resize(mesh.positions.size(), alpha);
            if (appended && i > 0) {  // a ring: its indices go after all the cores
                ringIndices.insert(ringIndices.end(), mesh.indices.begin() + static_cast<std::ptrdiff_t>(shellFirstIndex), mesh.indices.end());
                mesh.indices.resize(shellFirstIndex);
            }
        }
        if (!appended) {
            // Unreachable after pass 1; kept so a mesh never carries half a mask.
            mesh.positions.resize(firstVertex);
            mesh.indices.resize(firstIndex);
            ringIndices.resize(firstRingIndex);
            alphas.resize(firstVertex);
            ++report.refused;
            report.lines.push_back(format("Mask %u '%s' (%s) refused: MaskGeometry did not build its mesh", number, mask.name.c_str(), shapeName(mask.primitive)));
            continue;
        }
        ++report.drawn;
        report.shells += 1 + rings[k];
        report.lines.push_back(format("Mask %u '%s': %s, margin %.4f m, soft %.4f m in %u rings, real_world %.2f (alpha %.2f), %zu vertices %zu indices", number,
            mask.name.c_str(), describeShape(mask.primitive).c_str(), mask.marginM, mask.softM, rings[k], mask.realWorld, a0,
            mesh.positions.size() - firstVertex, mesh.indices.size() - firstIndex + ringIndices.size() - firstRingIndex));
    }
    report.coreIndices = static_cast<uint32_t>(mesh.indices.size());
    mesh.indices.insert(mesh.indices.end(), ringIndices.begin(), ringIndices.end());  // within the reserve
    return report.drawn > 0;
}

void MaskMeshStore::reserve(std::size_t vertices, std::size_t indices)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_mesh.positions.reserve(vertices);
    m_mesh.indices.reserve(indices);
    m_alphas.reserve(vertices);
}

bool MaskMeshStore::publish(const detection::Mesh& mesh, const std::vector<float>& alphas, const MaskMeshCounts& counts, std::string* why)
{
    if (alphas.size() != mesh.positions.size() || mesh.positions.size() > UINT32_MAX || mesh.indices.size() > UINT32_MAX) {
        if (why != nullptr) {
            *why = "the alphas don't match the vertices, or the mesh is past 32-bit counts";
        }
        return false;
    }
    // The full check (every alpha in 0..1, every index below the vertex count), here on
    // the writer thread, so the render thread only checks counts when it uploads (SR-07).
    static_assert(sizeof(detection::Vec3) == 3 * sizeof(float), "the mesh positions are packed floats");
    MaskMeshData data;
    data.positions = mesh.positions.empty() ? nullptr : reinterpret_cast<const float*>(mesh.positions.data());
    data.vertexCount = static_cast<uint32_t>(mesh.positions.size());
    data.indices = mesh.indices.empty() ? nullptr : mesh.indices.data();
    data.indexCount = static_cast<uint32_t>(mesh.indices.size());
    data.alphas = alphas.empty() ? nullptr : alphas.data();
    data.coreIndexCount = counts.coreIndices;
    MaskRendererError error;
    if (!checkMaskMesh(data, error)) {
        if (why != nullptr) {
            *why = error.text;
        }
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_mesh.positions.assign(mesh.positions.begin(), mesh.positions.end());  // within the reserved capacity: no allocation
    m_mesh.indices.assign(mesh.indices.begin(), mesh.indices.end());
    m_alphas.assign(alphas.begin(), alphas.end());
    m_counts = counts;
    ++m_generation;
    m_latest.store(m_generation, std::memory_order_release);
    return true;
}

uint64_t MaskMeshStore::generation() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_generation;
}

MaskMeshView MaskMeshStore::viewLocked() const
{
    static_assert(sizeof(detection::Vec3) == 3 * sizeof(float), "the mesh positions are packed floats");
    MaskMeshView view;
    view.positions = m_mesh.positions.empty() ? nullptr : reinterpret_cast<const float*>(m_mesh.positions.data());
    view.alphas = m_alphas.empty() ? nullptr : m_alphas.data();
    view.indices = m_mesh.indices.empty() ? nullptr : m_mesh.indices.data();
    view.vertexCount = static_cast<uint32_t>(m_mesh.positions.size());
    view.indexCount = static_cast<uint32_t>(m_mesh.indices.size());
    view.counts = m_counts;
    return view;
}

std::vector<LayerMask> layerMasksFromSettings(const MaskSettings& settings)
{
    LayerMask testBox;
    testBox.name = "test_box";
    detection::Box box;
    box.pose.orientation = mask::fromYawPitchRollDeg(settings.boxRotationDeg[0], settings.boxRotationDeg[1], settings.boxRotationDeg[2]);
    box.pose.position = {settings.boxCenterM[0], settings.boxCenterM[1], settings.boxCenterM[2]};
    box.halfExtents = {0.5f * settings.boxSizeM[0], 0.5f * settings.boxSizeM[1], 0.5f * settings.boxSizeM[2]};
    testBox.primitive = box;
    testBox.marginM = 0.0f;
    testBox.softM = 0.0f;
    testBox.softSteps = 0;
    testBox.realWorld = 1.0f;
    return {testBox};
}
}  // namespace srxr
