#include "KeyQueue.hpp"

namespace
{
constexpr unsigned kCapacity = 64;
char g_keys[kCapacity];
unsigned g_head = 0;  // next to read
unsigned g_count = 0;
}  // namespace

void pushKeyChar(char c)
{
    if (g_count == kCapacity) return;
    g_keys[(g_head + g_count) % kCapacity] = c;
    ++g_count;
}

bool popKeyChar(char& c)
{
    if (g_count == 0) return false;
    c = g_keys[g_head];
    g_head = (g_head + 1) % kCapacity;
    --g_count;
    return true;
}
