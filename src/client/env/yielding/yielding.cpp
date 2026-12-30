#include "client/env/yielding/yielding.hpp"

#include "core/diagnostics/log.hpp"
#include "core/emulator/emu_threads.hpp"
#include "core/execution/execution.hpp"
#include "core/globals.hpp"
#include "core/scheduler/scheduler.hpp"

#include <lgc.h>
#include <lualib.h>

static void SehInvoke(const std::function<void()>& fn)
{
    __try
    {
        fn();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        LOGF("Yielding", "Resume callback raised exception 0x%08lX", GetExceptionCode());
    }
}

void Yielding::RunYield()
{
    // Periodic forced full GC disabled: on the new client the step hook can
    // run on a different scheduler thread than the one executing game scripts,
    // and a full GC on the shared global state races with the client's own
    // Lua execution (observed as a null proto in the interpreter). The client
    // already runs its own incremental GC.
    std::queue<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
        if (Shared::YieldQueue.empty())
            return;
        batch.swap(Shared::YieldQueue);
    }

    while (!batch.empty())
    {
        SehInvoke(batch.front());
        batch.pop();
    }
}

int Yielding::YieldExecution(lua_State* L, const std::function<Yielded()>& YieldingClosure)
{
    Execution::RecordYield(L);
    const uint64_t Generation = Shared::StateGeneration.load();
    // shared->scriptContext points to an interface subobject, while Resume
    // expects the native ScriptContext owner plus its Face offset.
    const uintptr_t ScriptContext = task_scheduler::GetScriptContext(Shared::LastDataModel);
    if (!ScriptContext)
        luaL_error(L, "cannot yield without the active ScriptContext");
    lua_pushthread(L);
    int YieldedThreadRef = lua_ref(L, -1);
    lua_pop(L, 1);
    LOGF("Yielding", "yield L=%p ref=%d status=%d ci=%p base_ci=%p stack=%p top=%p base=%p", reinterpret_cast<void*>(L),
         YieldedThreadRef, static_cast<int>(L->status), reinterpret_cast<void*>(L->ci),
         reinterpret_cast<void*>(L->base_ci), reinterpret_cast<void*>(L->stack), reinterpret_cast<void*>(L->top),
         reinterpret_cast<void*>(L->base));

    EmuThreads::Spawn(
        [=]
        {
            Yielded ResumeFunction = YieldingClosure();
            if (Generation != Shared::StateGeneration.load())
                return;

            {
                std::lock_guard<std::mutex> lock(Shared::YieldQueueMutex);
                Shared::YieldQueue.emplace(
                    [=]() -> void
                    {
                        if (Generation != Shared::StateGeneration.load())
                            return;
                        RBX::LiveThreadRef YieldingLuaThreadObject{};
                        YieldingLuaThreadObject.thread = L;
                        YieldingLuaThreadObject.thread_ref = YieldedThreadRef;
                        RBX::LiveThreadRef* YieldingLuaThread = &YieldingLuaThreadObject;

                        RBX::debugger_result_t YieldState{};

                        // The resume callback must never escape: ScriptContextResume has to be
                        // reached or the yielding thread stays suspended forever and whatever
                        // it was running never finishes (this stranded whole UNC runs). A
                        // throwing resume is converted into a normal Lua error value so the
                        // thread still unwinds and its caller sees a failure instead of a hang.
                        int Results = 0;
                        LOGF("Yielding",
                             "resume L=%p ref=%d status=%d ci=%p base_ci=%p stack=%p top=%p base=%p nCcalls=%u",
                             reinterpret_cast<void*>(L), YieldedThreadRef, static_cast<int>(L->status),
                             reinterpret_cast<void*>(L->ci), reinterpret_cast<void*>(L->base_ci),
                             reinterpret_cast<void*>(L->stack), reinterpret_cast<void*>(L->top),
                             reinterpret_cast<void*>(L->base), static_cast<unsigned>(L->nCcalls));
                        __try
                        {
                            Results = ResumeFunction(L);
                        }
                        __except (EXCEPTION_EXECUTE_HANDLER)
                        {
                            LOGF("Yielding", "Resume body raised 0x%08lX; resuming with error", GetExceptionCode());
                            lua_pushstring(L, "yielding: resume callback raised a native exception");
                            Results = 1;
                        }

                        Roblox::ScriptContextResume(ScriptContext + Offsets::ExtraSpace::ScriptContextToResume,
                                                    &YieldState, &YieldingLuaThread, Results, false, nullptr);
                        LOGF("Yielding", "resumed L=%p ref=%d status=%d ci=%p", reinterpret_cast<void*>(L),
                             YieldedThreadRef, static_cast<int>(L->status), reinterpret_cast<void*>(L->ci));

                        lua_unref(L, YieldedThreadRef);
                    });
            }
        })
        .detach();

    return lua_yield(L, NULL);
}
