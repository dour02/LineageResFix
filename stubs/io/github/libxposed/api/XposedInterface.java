package io.github.libxposed.api;

import java.lang.reflect.Executable;

/** 编译期占位：仅声明本模块用到的部分，运行时由框架提供真实实现。 */
public interface XposedInterface {
    int API_101 = 101;
    int API_102 = 102;

    interface Chain {
        Executable getExecutable();
        Object getThisObject();
        Object getArg(int index);
        Object proceed() throws Throwable;
    }

    interface Hooker {
        Object intercept(Chain chain) throws Throwable;
    }

    interface HookHandle {
        void unhook();
    }

    interface HookBuilder {
        HookBuilder setPriority(int priority);
        HookHandle intercept(Hooker hooker);
    }

    HookBuilder hook(Executable origin);

    void log(int priority, String tag, String msg);

    void log(int priority, String tag, String msg, Throwable tr);
}
