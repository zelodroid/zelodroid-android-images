package com.zelodroid.check;

/** Native probes loaded from libcheckprobe.so. */
final class Native {
    static {
        System.loadLibrary("checkprobe");
    }

    private Native() {
    }

    /** Reads through libc, which the procfilter hooks replace. */
    static native String readLibc(String path);

    /** Reads through a raw syscall, which bypasses libc hooks. */
    static native String readSyscall(String path);
}
