package com.zelodroid.check;

/**
 * What a flagged check means for the 0.6.0 identity stack (plan §6 C5, audit #20):
 * every flag is marked as one of three dispositions.
 *
 * - identity:      the system-wide identity stack owns it (profile props, staging,
 *                  modules, image apps) — on a correctly staged device it is green.
 * - harness-limit: accepted platform limit of the container (R14 accepted list).
 * - fix-needed:    known gap that still needs the root/hook hiding stage.
 */
final class Disposition {
    private Disposition() {
    }

    static String of(String id) {
        switch (id) {
            // Accepted platform limits (R14 ACCEPTED LIMIT list).
            case "container.cgroup":
            case "container.overlay":
            case "container.overlay_libc":
            case "container.overlay_syscall":
            case "container.overlay_child":
            case "emu.uname_mismatch":
            case "emu.camera":
            case "emu.build_hardware":
            case "ads.build_hardware":
            case "attest.keystore_level":
            case "attest.widevine":
            case "debug.adb":
            case "debug.developer":
            case "hook.tracer_pid":
            case "hook.frida_port":
                return "harness-limit";
            // The Check app itself is installed over adb (testing only), so its
            // own installer is always null; device apps are baked in the image.
            case "installer.sideload":
            case "ads.installer":
                return "harness-limit";
            // Root / hook hiding is the pending second stage (Shamiko / HMA / Zygisk).
            case "root.su_paths":
            case "root.magisk_mount":
            case "root.magisk_pkg":
            case "root.lsposed_pkg":
            case "root.hma_pkg":
            case "hook.lspd_maps":
            case "hook.lspd_maps_libc":
            case "hook.lspd_maps_syscall":
            case "hook.xposed_class":
            case "ads.root_su":
            case "ads.magisk_pkg":
            case "ads.hook_maps":
                return "fix-needed";
            // Everything else is an identity-surface value the profile controls.
            default:
                return "identity";
        }
    }
}
