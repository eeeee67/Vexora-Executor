// Vexora executor closure hook registry.
#include "lobject.h"

namespace
{
struct HookEntry
{
    Closure* target;
    Closure* hook;
};
constexpr int kMaxHooks = 256;
HookEntry g_hooks[kMaxHooks];
int g_hookCount = 0;
}

extern "C" Closure* VexoraLookupClosureHook(Closure* cl)
{
    if (g_hookCount == 0 || !cl)
        return nullptr;
    for (int i = 0; i < g_hookCount; ++i)
    {
        if (g_hooks[i].target == cl)
            return g_hooks[i].hook;
    }
    return nullptr;
}

extern "C" void VexoraSetClosureHook(Closure* target, Closure* hook)
{
    if (!target || !hook)
        return;
    for (int i = 0; i < g_hookCount; ++i)
    {
        if (g_hooks[i].target == target)
        {
            g_hooks[i].hook = hook;
            return;
        }
    }
    if (g_hookCount < kMaxHooks)
    {
        g_hooks[g_hookCount].target = target;
        g_hooks[g_hookCount].hook = hook;
        ++g_hookCount;
    }
}

extern "C" bool VexoraClearClosureHook(Closure* target)
{
    for (int i = 0; i < g_hookCount; ++i)
    {
        if (g_hooks[i].target == target)
        {
            g_hooks[i] = g_hooks[g_hookCount - 1];
            --g_hookCount;
            return true;
        }
    }
    return false;
}

extern "C" void VexoraClearAllClosureHooks()
{
    g_hookCount = 0;
}
