package io.github.libxposed.api;

import java.lang.reflect.Executable;

/** 编译期占位。 */
public class XposedInterfaceWrapper implements XposedInterface {
    @Override public final HookBuilder hook(Executable origin) { throw new UnsupportedOperationException(); }
    @Override public final void log(int priority, String tag, String msg) { throw new UnsupportedOperationException(); }
    @Override public final void log(int priority, String tag, String msg, Throwable tr) { throw new UnsupportedOperationException(); }
    public final int getApiVersion() { throw new UnsupportedOperationException(); }
}
