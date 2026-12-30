// wifi_mock.cpp - minimal android.hardware.wifi AIDL HAL mock for the
// ZeloDroid Android 14 lab (P3: give WifiService a vendor Wi-Fi HAL).
//
// Why: the golden-v5 image ships the com.android.wifi APEX (framework-wifi.jar,
// service-wifi.jar), wificond and the wifi.rc/init plumbing, but there is no
// Wi-Fi HAL at all. WifiNative logs "Vendor Hal not supported, ignoring start"
// / "... ignoring createStaIface", WifiClientModeManager then fails in
// WifiCondManager/wificond ("No wiphy is found") and WifiController goes
// EnabledState -> CMD_STA_START_FAILURE -> DisabledState.
//
// This mock registers the AIDL service "android.hardware.wifi.IWifi/default"
// (VINTF-stable; needs the device manifest fragment zelodroid-wifi.xml:
//   <hal format="aidl"><name>android.hardware.wifi</name>
//   <fqname>IWifi/default</fqname></hal>)
// and answers the calls HalDeviceManager / WifiVendorHal / WifiNative make:
//
//   IWifi         getChip(0)->IWifiChip, getChipIds()->[0], isStarted(),
//                 registerEventCallback(cb), start() -> cb.onStart(),
//                 stop() -> cb.onStop()
//   IWifiChip     getId()->0, getAvailableModes()->1 ChipMode id 0 with a
//                 STA concurrency limit, getMode()->0, configureChip(mode)
//                 -> onChipReconfigured(mode), createStaIface()->wlan0 binder
//                 (+ onIfaceAdded), getStaIfaceNames()/getStaIface(name),
//                 removeStaIface(name) (+ onIfaceRemoved), getFeatureSet(),
//                 getWifiChipCapabilities(), getSupportedRadioCombinations(),
//                 setCountryCode/setCoexUnsafeChannels/
//                 enableStaChannelForPeerNetwork/... (void, ok)
//   IWifiStaIface getName()->"wlan0", registerEventCallback(cb),
//                 setScanMode(bool), enableLinkLayerStatsCollection(bool),
//                 startRssiMonitoring/startBackgroundScan/... (void, ok)
//
// Scanning on Android 14 does NOT go through IWifiStaIface (it is done by
// wificond / IWifiScannerImpl), and IWifiStaIface has no startScan/getScanResults
///getScanData methods in the android14-release AIDL. So no fake scan result
// can be produced from this HAL; see infra/lab/p3-wifi/NOTES.md.
//
// Every transaction is logged under tag "wifi-mock" (code + result) so the
// probe log shows exactly what the framework asked for.
//
// Wire format: AIDL NDK transaction layout spoken directly (no AIDL compiler):
//   request: interface header consumed by libbinder; args are AParcel data
//   reply:   AParcel_writeStatusHeader(ok) then return value / out args
//            (AParcel_writeInt32 / Bool / StrongBinder / String / arrays,
//            structured parcelables = int32 total size incl. itself + fields)
//   codes:   FIRST_CALL_TRANSACTION(1) + method id in declaration order;
//            getInterfaceVersion = 0x00ffffff, getInterfaceHash = 0x01000000
//   ServiceSpecificException(code): WifiStatusCode enum (0 SUCCESS,
//            4 ERROR_NOT_SUPPORTED, 5 ERROR_NOT_AVAILABLE, ...)
//
// Build (arm64, NDK r27c, no AIDL compiler, no device libs):
//   aarch64-linux-android34-clang++ -std=c++17 -O2 -fPIE -pie \
//       -o wifi-mock.bin wifi_mock.cpp -static-libstdc++ \
//       -Wl,--exclude-libs,libunwind.a -Wl,--exclude-libs,libatomic.a \
//       -lbinder_ndk -llog -ldl

#include <android/binder_ibinder.h>
#include <android/binder_parcel.h>
#include <android/binder_status.h>
#include <android/log.h>
#include <dlfcn.h>

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define LOG_TAG "wifi-mock"

// Lines go to logcat (tag wifi-mock) and to stderr, which main() redirects to
// /data/adb/zelodroid/wifi-mock.log so the probe can read them from the disk
// even if the logcat buffer is rotated/cleared (e.g. system_server restart).
void logLine(int prio, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    __android_log_vprint(prio, LOG_TAG, fmt, ap);
    va_end(ap);
    va_list ap2;
    va_start(ap2, fmt);
    fprintf(stderr, "[wifi-mock] ");
    vfprintf(stderr, fmt, ap2);
    fprintf(stderr, "\n");
    fflush(stderr);
    va_end(ap2);
}
#define LOGI(...) logLine(ANDROID_LOG_INFO, __VA_ARGS__)
#define LOGW(...) logLine(ANDROID_LOG_WARN, __VA_ARGS__)
#define LOGE(...) logLine(ANDROID_LOG_ERROR, __VA_ARGS__)

namespace {

template <typename T>
T resolveNdkSymbol(const char* name) {
    void* sym = dlsym(RTLD_DEFAULT, name);
    if (sym == nullptr) LOGE("missing libbinder_ndk symbol %s", name);
    return reinterpret_cast<T>(sym);
}

constexpr const char* kIWifiDescriptor = "android.hardware.wifi.IWifi";
constexpr const char* kChipDescriptor = "android.hardware.wifi.IWifiChip";
constexpr const char* kStaDescriptor = "android.hardware.wifi.IWifiStaIface";
constexpr const char* kIWifiCbDescriptor = "android.hardware.wifi.IWifiEventCallback";
constexpr const char* kChipCbDescriptor = "android.hardware.wifi.IWifiChipEventCallback";
constexpr const char* kStaCbDescriptor = "android.hardware.wifi.IWifiStaIfaceEventCallback";
constexpr const char* kServiceName = "android.hardware.wifi.IWifi/default";

// android14-release AIDL method ids = FIRST_CALL_TRANSACTION(1) + id.
enum : transaction_code_t {
    // IWifi
    kTxGetChip = 1,                 // IWifiChip getChip(int chipId)
    kTxGetChipIds = 2,              // int[] getChipIds()
    kTxIsStarted = 3,               // boolean isStarted()
    kTxRegisterEventCallback = 4,   // void registerEventCallback(IWifiEventCallback)
    kTxStart = 5,                   // void start()
    kTxStop = 6,                    // void stop()

    // IWifiChip
    kTxChipConfigureChip = 1,       // void configureChip(int modeId)
    kTxChipCreateApIface = 2,
    kTxChipCreateBridgedApIface = 3,
    kTxChipCreateNanIface = 4,
    kTxChipCreateP2pIface = 5,
    kTxChipCreateRttController = 6,
    kTxChipCreateStaIface = 7,      // IWifiStaIface createStaIface()
    kTxChipEnableDebugErrorAlerts = 8,
    kTxChipFlushRingBufferToFile = 9,
    kTxChipForceDumpToDebugRingBuffer = 10,
    kTxChipGetApIface = 11,
    kTxChipGetApIfaceNames = 12,
    kTxChipGetAvailableModes = 13,  // ChipMode[] getAvailableModes()
    kTxChipGetFeatureSet = 14,      // int getFeatureSet()
    kTxChipGetDebugHostWakeReasonStats = 15,
    kTxChipGetDebugRingBuffersStatus = 16,
    kTxChipGetId = 17,              // int getId()
    kTxChipGetMode = 18,            // int getMode()
    kTxChipGetNanIface = 19,
    kTxChipGetNanIfaceNames = 20,
    kTxChipGetP2pIface = 21,
    kTxChipGetP2pIfaceNames = 22,
    kTxChipGetStaIface = 23,        // IWifiStaIface getStaIface(String)
    kTxChipGetStaIfaceNames = 24,   // String[] getStaIfaceNames()
    kTxChipGetSupportedRadioCombinations = 25,
    kTxChipGetWifiChipCapabilities = 26,
    kTxChipGetUsableChannels = 27,
    kTxChipSetAfcChannelAllowance = 28,
    kTxChipRegisterEventCallback = 29,  // void registerEventCallback(IWifiChipEventCallback)
    kTxChipRemoveApIface = 30,
    kTxChipRemoveIfaceInstanceFromBridgedApIface = 31,
    kTxChipRemoveNanIface = 32,
    kTxChipRemoveP2pIface = 33,
    kTxChipRemoveStaIface = 34,     // void removeStaIface(String)
    kTxChipRequestChipDebugInfo = 35,
    kTxChipRequestDriverDebugDump = 36,
    kTxChipRequestFirmwareDebugDump = 37,
    kTxChipResetTxPowerScenario = 38,
    kTxChipSelectTxPowerScenario = 39,
    kTxChipSetCoexUnsafeChannels = 40,
    kTxChipSetCountryCode = 41,
    kTxChipSetLatencyMode = 42,
    kTxChipSetMultiStaPrimaryConnection = 43,
    kTxChipSetMultiStaUseCase = 44,
    kTxChipStartLoggingToDebugRingBuffer = 45,
    kTxChipStopLoggingToDebugRingBuffer = 46,
    kTxChipTriggerSubsystemRestart = 47,
    kTxChipEnableStaChannelForPeerNetwork = 48,
    kTxChipSetMloMode = 49,

    // IWifiStaIface
    kTxStaGetName = 1,              // String getName()
    kTxStaConfigureRoaming = 2,
    kTxStaDisableLinkLayerStatsCollection = 3,
    kTxStaEnableLinkLayerStatsCollection = 4,
    kTxStaEnableNdOffload = 5,
    kTxStaGetApfPacketFilterCapabilities = 6,
    kTxStaGetBackgroundScanCapabilities = 7,
    kTxStaGetFeatureSet = 8,        // int getFeatureSet()
    kTxStaGetDebugRxPacketFates = 9,
    kTxStaGetDebugTxPacketFates = 10,
    kTxStaGetFactoryMacAddress = 11,
    kTxStaGetLinkLayerStats = 12,
    kTxStaGetRoamingCapabilities = 13,
    kTxStaInstallApfPacketFilter = 14,
    kTxStaReadApfPacketFilterData = 15,
    kTxStaRegisterEventCallback = 16,  // void registerEventCallback(IWifiStaIfaceEventCallback)
    kTxStaSetMacAddress = 17,
    kTxStaSetRoamingState = 18,
    kTxStaSetScanMode = 19,         // void setScanMode(boolean)
    kTxStaStartBackgroundScan = 20,
    kTxStaStartDebugPacketFateMonitoring = 21,
    kTxStaStartRssiMonitoring = 22,
    kTxStaStartSendingKeepAlivePackets = 23,
    kTxStaStopBackgroundScan = 24,
    kTxStaStopRssiMonitoring = 25,
    kTxStaStopSendingKeepAlivePackets = 26,
    kTxStaSetDtimMultiplier = 27,

    // Callbacks
    kCbOnFailure = 1,          // IWifiEventCallback.onFailure(WifiStatusCode)
    kCbOnStart = 2,            // IWifiEventCallback.onStart()
    kCbOnStop = 3,             // IWifiEventCallback.onStop()
    kCbOnSubsystemRestart = 4, // IWifiEventCallback.onSubsystemRestart(WifiStatusCode)
    kChipCbOnChipReconfigureFailure = 1,
    kChipCbOnChipReconfigured = 2,  // (int modeId)
    kChipCbOnDebugErrorAlert = 3,
    kChipCbOnDebugRingBufferDataAvailable = 4,
    kChipCbOnIfaceAdded = 5,        // (IfaceType type, String name)
    kChipCbOnIfaceRemoved = 6,      // (IfaceType type, String name)
    kChipCbOnRadioModeChange = 7,

    kMetaGetInterfaceVersion = 0x00ffffff,  // FIRST_CALL_TRANSACTION + 0xfffffe
    kMetaGetInterfaceHash = 0x01000000,     // FIRST_CALL_TRANSACTION + 0xffffff
};

// WifiStatusCode enum values
constexpr int32_t kStatusSuccess = 0;
constexpr int32_t kStatusErrorNotSupported = 4;
constexpr int32_t kStatusErrorNotAvailable = 5;
constexpr int32_t kStatusErrorNotStarted = 6;
constexpr int32_t kIfaceTypeSta = 0;

struct MockState {
    std::mutex lock;
    AIBinder* wifiCb = nullptr;   // IWifiEventCallback (owned strong ref)
    AIBinder* chipCb = nullptr;   // IWifiChipEventCallback
    AIBinder* staCb = nullptr;    // IWifiStaIfaceEventCallback
    AIBinder* wifi = nullptr;     // IWifi service binder (owned)
    AIBinder* chip = nullptr;     // IWifiChip binder (owned)
    AIBinder* sta = nullptr;      // IWifiStaIface binder (owned)
    bool started = false;
    bool staPresent = false;
    int32_t mode = 0;
    int32_t txnCount = 0;
};

MockState g;
AIBinder_Class* gWifiCbClass = nullptr;
AIBinder_Class* gChipCbClass = nullptr;
AIBinder_Class* gStaCbClass = nullptr;

// --- AIDL reply helpers ------------------------------------------------------

binder_status_t replyOk(AParcel* out) {
    AStatus* status = AStatus_newOk();
    binder_status_t ret = AParcel_writeStatusHeader(out, status);
    AStatus_delete(status);
    return ret;
}

binder_status_t replyServiceError(AParcel* out, int32_t code) {
    AStatus* status = AStatus_fromServiceSpecificError(code);
    binder_status_t ret = AParcel_writeStatusHeader(out, status);
    AStatus_delete(status);
    return ret;
}

void writeIntArray(AParcel* out, const std::vector<int32_t>& v) {
    AParcel_writeInt32(out, static_cast<int32_t>(v.size()));
    for (int32_t x : v) AParcel_writeInt32(out, x);
}

void writeStringArray(AParcel* out, const std::vector<std::string>& v) {
    AParcel_writeInt32(out, static_cast<int32_t>(v.size()));
    for (const auto& s : v) AParcel_writeString(out, s.c_str(), static_cast<int32_t>(s.size()));
}

// --- callback invocations (oneway AIDL callbacks) ----------------------------

void transactCallback(AIBinder* cb, transaction_code_t code, AParcel** in) {
    AParcel* out = nullptr;
    binder_status_t ret = AIBinder_transact(cb, code, in, &out, 0);
    if (out != nullptr) AParcel_delete(out);
    if (ret != STATUS_OK) LOGW("callback transact code=%u failed: %d", code, ret);
}

AIBinder* refCb(AIBinder*& slot) {
    std::lock_guard<std::mutex> lock(g.lock);
    if (slot != nullptr) AIBinder_incStrong(slot);
    return slot;
}

void storeCb(AIBinder*& slot, AIBinder* cb, AIBinder_Class* cls, const char* what) {
    if (cb != nullptr && cls != nullptr && !AIBinder_associateClass(cb, cls)) {
        LOGW("%s: callback class association failed", what);
    }
    std::lock_guard<std::mutex> lock(g.lock);
    if (slot != nullptr) AIBinder_decStrong(slot);
    slot = cb;  // takes over the strong ref from the parcel
}

void notifyWifiStart() {
    AIBinder* cb = refCb(g.wifiCb);
    if (cb == nullptr) { LOGI("no IWifiEventCallback registered; skip onStart"); return; }
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        LOGI("-> IWifiEventCallback.onStart()");
        transactCallback(cb, kCbOnStart, &in);
    }
    AIBinder_decStrong(cb);
}

void notifyWifiStop() {
    AIBinder* cb = refCb(g.wifiCb);
    if (cb == nullptr) return;
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        LOGI("-> IWifiEventCallback.onStop()");
        transactCallback(cb, kCbOnStop, &in);
    }
    AIBinder_decStrong(cb);
}

void notifyChipReconfigured(int32_t modeId) {
    AIBinder* cb = refCb(g.chipCb);
    if (cb == nullptr) return;
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        AParcel_writeInt32(in, modeId);
        LOGI("-> IWifiChipEventCallback.onChipReconfigured(%d)", modeId);
        transactCallback(cb, kChipCbOnChipReconfigured, &in);
    }
    AIBinder_decStrong(cb);
}

void notifyChipIface(transaction_code_t code, int32_t type, const char* name) {
    AIBinder* cb = refCb(g.chipCb);
    if (cb == nullptr) return;
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        AParcel_writeInt32(in, type);
        AParcel_writeString(in, name, static_cast<int32_t>(std::strlen(name)));
        LOGI("-> IWifiChipEventCallback.%s(type=%d, name=%s)",
             code == kChipCbOnIfaceAdded ? "onIfaceAdded" : "onIfaceRemoved", type, name);
        transactCallback(cb, code, &in);
    }
    AIBinder_decStrong(cb);
}

// --- IWifi -------------------------------------------------------------------

// ChipMode[] getAvailableModes(): one mode, id 0, one concurrency combination
// with a single limit { types = [STA], maxIfaces = 1 }.
// Java read side (AIDL compiler android14-release, aidl_to_java.cpp):
//   array return  -> _reply.createTypedArray(CREATOR): int32 N, then per
//                    element readTypedObject: int32 present(1), then
//                    createFromParcel -> readFromParcel
//   readFromParcel: int32 total size (incl. itself), fields, checks
//                    startPos + total == endPos ("Overflow in the size of
//                    parcelable"). A parcelable FIELD in a parcelable is also
//                    read via readTypedObject (present int!) and a parcelable
//                    array field via readTypedArray (count, present, ...).
//   -- lab run 52745770993: missing the per-element present int crashed
//      system_server (BadParcelableException in ChipMode.readFromParcel).
// sizes: limit  total = 4 + (4+4*1 types) + 4 maxIfaces               = 16
//        combo  total = 4 + 4 count + (4 present + 16 limit)          = 28
//        mode   total = 4 + 4 id + 4 count + (4 present + 28 combo)   = 44
void writeAvailableModes(AParcel* out) {
    constexpr int32_t kLimitSize = 16;
    constexpr int32_t kComboSize = 28;
    constexpr int32_t kModeSize = 44;
    AParcel_writeInt32(out, 1);             // ChipMode[] count
    AParcel_writeInt32(out, 1);             // ChipMode present
    AParcel_writeInt32(out, kModeSize);     // ChipMode total size
    AParcel_writeInt32(out, 0);             // id
    AParcel_writeInt32(out, 1);             // availableCombinations count
    AParcel_writeInt32(out, 1);             // ChipConcurrencyCombination present
    AParcel_writeInt32(out, kComboSize);    // ChipConcurrencyCombination size
    AParcel_writeInt32(out, 1);             // limits count
    AParcel_writeInt32(out, 1);             // ChipConcurrencyCombinationLimit present
    AParcel_writeInt32(out, kLimitSize);    // ChipConcurrencyCombinationLimit size
    AParcel_writeInt32(out, 1);             // types count
    AParcel_writeInt32(out, 0);             // IfaceConcurrencyType.STA
    AParcel_writeInt32(out, 1);             // maxIfaces
}

binder_status_t wifiOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* in,
                               AParcel* out) {
    switch (code) {
        case kTxGetChip: {
            int32_t chipId = -1;
            AParcel_readInt32(in, &chipId);
            if (chipId != 0) return replyServiceError(out, kStatusErrorNotAvailable);
            LOGI("IWifi.getChip(%d) -> IWifiChip", chipId);
            replyOk(out);
            AParcel_writeStrongBinder(out, g.chip);
            return STATUS_OK;
        }
        case kTxGetChipIds: {
            LOGI("IWifi.getChipIds() -> [0]");
            replyOk(out);
            writeIntArray(out, {0});
            return STATUS_OK;
        }
        case kTxIsStarted: {
            bool started;
            {
                std::lock_guard<std::mutex> lock(g.lock);
                started = g.started;
            }
            LOGI("IWifi.isStarted() -> %d", started ? 1 : 0);
            replyOk(out);
            AParcel_writeBool(out, started);
            return STATUS_OK;
        }
        case kTxRegisterEventCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) != STATUS_OK || cb == nullptr) {
                LOGW("IWifi.registerEventCallback: null callback");
                return replyServiceError(out, kStatusErrorNotAvailable);
            }
            storeCb(g.wifiCb, cb, gWifiCbClass, "IWifi.registerEventCallback");
            LOGI("IWifi.registerEventCallback(%p)", static_cast<void*>(cb));
            return replyOk(out);
        }
        case kTxStart: {
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.started = true;
            }
            LOGI("IWifi.start()");
            replyOk(out);
            notifyWifiStart();
            return STATUS_OK;
        }
        case kTxStop: {
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.started = false;
            }
            LOGI("IWifi.stop()");
            replyOk(out);
            notifyWifiStop();
            return STATUS_OK;
        }
        case kMetaGetInterfaceVersion: {
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        }
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IWifi unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

// --- IWifiChip ---------------------------------------------------------------

binder_status_t chipOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* in,
                               AParcel* out) {
    switch (code) {
        case kTxChipConfigureChip: {
            int32_t modeId = -1;
            AParcel_readInt32(in, &modeId);
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.mode = modeId;
            }
            LOGI("IWifiChip.configureChip(%d)", modeId);
            replyOk(out);
            notifyChipReconfigured(modeId);
            return STATUS_OK;
        }
        case kTxChipCreateStaIface: {
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.staPresent = true;
            }
            LOGI("IWifiChip.createStaIface() -> IWifiStaIface(wlan0)");
            replyOk(out);
            AParcel_writeStrongBinder(out, g.sta);
            notifyChipIface(kChipCbOnIfaceAdded, kIfaceTypeSta, "wlan0");
            return STATUS_OK;
        }
        case kTxChipCreateApIface:
        case kTxChipCreateBridgedApIface:
        case kTxChipCreateNanIface:
        case kTxChipCreateP2pIface:
        case kTxChipCreateRttController:
            LOGW("IWifiChip unsupported create tx %u -> ERROR_NOT_SUPPORTED", code);
            return replyServiceError(out, kStatusErrorNotSupported);
        case kTxChipEnableDebugErrorAlerts:
        case kTxChipFlushRingBufferToFile:
        case kTxChipForceDumpToDebugRingBuffer:
        case kTxChipSetAfcChannelAllowance:
        case kTxChipRemoveApIface:
        case kTxChipRemoveIfaceInstanceFromBridgedApIface:
        case kTxChipRemoveNanIface:
        case kTxChipRemoveP2pIface:
        case kTxChipResetTxPowerScenario:
        case kTxChipSelectTxPowerScenario:
        case kTxChipSetCoexUnsafeChannels:
        case kTxChipSetCountryCode:
        case kTxChipSetLatencyMode:
        case kTxChipSetMultiStaPrimaryConnection:
        case kTxChipSetMultiStaUseCase:
        case kTxChipStartLoggingToDebugRingBuffer:
        case kTxChipStopLoggingToDebugRingBuffer:
        case kTxChipTriggerSubsystemRestart:
        case kTxChipEnableStaChannelForPeerNetwork:
        case kTxChipSetMloMode: {
            LOGI("IWifiChip tx %u -> ok", code);
            return replyOk(out);
        }
        case kTxChipRemoveStaIface: {
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.staPresent = false;
            }
            LOGI("IWifiChip.removeStaIface()");
            replyOk(out);
            notifyChipIface(kChipCbOnIfaceRemoved, kIfaceTypeSta, "wlan0");
            return STATUS_OK;
        }
        case kTxChipGetApIface:
        case kTxChipGetNanIface:
        case kTxChipGetP2pIface:
            LOGI("IWifiChip getAp/Nan/P2pIface tx %u -> null", code);
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxChipGetStaIface: {
            bool present;
            {
                std::lock_guard<std::mutex> lock(g.lock);
                present = g.staPresent;
            }
            LOGI("IWifiChip.getStaIface() -> %s", present ? "IWifiStaIface(wlan0)" : "null");
            replyOk(out);
            AParcel_writeStrongBinder(out, present ? g.sta : nullptr);
            return STATUS_OK;
        }
        case kTxChipGetApIfaceNames:
        case kTxChipGetNanIfaceNames:
        case kTxChipGetP2pIfaceNames:
            LOGI("IWifiChip iface names tx %u -> []", code);
            replyOk(out);
            writeStringArray(out, {});
            return STATUS_OK;
        case kTxChipGetStaIfaceNames: {
            bool present;
            {
                std::lock_guard<std::mutex> lock(g.lock);
                present = g.staPresent;
            }
            LOGI("IWifiChip.getStaIfaceNames() -> %s", present ? "[wlan0]" : "[]");
            replyOk(out);
            if (present) writeStringArray(out, {"wlan0"});
            else writeStringArray(out, {});
            return STATUS_OK;
        }
        case kTxChipGetAvailableModes: {
            LOGI("IWifiChip.getAvailableModes() -> 1 mode (id 0, STA x1)");
            replyOk(out);
            writeAvailableModes(out);
            return STATUS_OK;
        }
        case kTxChipGetFeatureSet: {
            // FeatureSetMask bits: keep 0 (no special vendor features advertised).
            LOGI("IWifiChip.getFeatureSet() -> 0");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxChipGetId: {
            LOGI("IWifiChip.getId() -> 0");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxChipGetMode: {
            int32_t mode;
            {
                std::lock_guard<std::mutex> lock(g.lock);
                mode = g.mode;
            }
            LOGI("IWifiChip.getMode() -> %d", mode);
            replyOk(out);
            AParcel_writeInt32(out, mode);
            return STATUS_OK;
        }
        case kTxChipGetSupportedRadioCombinations: {
            LOGI("IWifiChip.getSupportedRadioCombinations() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);  // empty WifiRadioCombination[]
            return STATUS_OK;
        }
        case kTxChipGetWifiChipCapabilities: {
            // WifiChipCapabilities { int maxMloAssociationLinkCount;
            //   int maxMloStrLinkCount; int maxConcurrentTdlsSessionCount; }
            LOGI("IWifiChip.getWifiChipCapabilities() -> {0,0,0}");
            replyOk(out);
            AParcel_writeInt32(out, 1);   // present (readTypedObject)
            AParcel_writeInt32(out, 16);  // total size: 4 + 3*4
            AParcel_writeInt32(out, 0);
            AParcel_writeInt32(out, 0);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxChipGetUsableChannels: {
            LOGI("IWifiChip.getUsableChannels() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);  // empty WifiUsableChannel[]
            return STATUS_OK;
        }
        case kTxChipGetDebugRingBuffersStatus: {
            LOGI("IWifiChip.getDebugRingBuffersStatus() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxChipGetDebugHostWakeReasonStats:
        case kTxChipRequestChipDebugInfo:
            LOGI("IWifiChip debug stats tx %u -> ERROR_NOT_SUPPORTED", code);
            return replyServiceError(out, kStatusErrorNotSupported);
        case kTxChipRequestDriverDebugDump:
        case kTxChipRequestFirmwareDebugDump: {
            static const int8_t kEmpty = 0;
            LOGI("IWifiChip debug dump tx %u -> []", code);
            replyOk(out);
            AParcel_writeByteArray(out, &kEmpty, 0);
            return STATUS_OK;
        }
        case kTxChipRegisterEventCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) != STATUS_OK || cb == nullptr) {
                LOGW("IWifiChip.registerEventCallback: null callback");
                return replyServiceError(out, kStatusErrorNotAvailable);
            }
            storeCb(g.chipCb, cb, gChipCbClass, "IWifiChip.registerEventCallback");
            LOGI("IWifiChip.registerEventCallback(%p)", static_cast<void*>(cb));
            return replyOk(out);
        }
        case kMetaGetInterfaceVersion: {
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        }
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IWifiChip unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

// --- IWifiStaIface -----------------------------------------------------------

binder_status_t staOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* in,
                              AParcel* out) {
    switch (code) {
        case kTxStaGetName: {
            LOGI("IWifiStaIface.getName() -> wlan0");
            replyOk(out);
            AParcel_writeString(out, "wlan0", 5);
            return STATUS_OK;
        }
        case kTxStaGetFeatureSet: {
            LOGI("IWifiStaIface.getFeatureSet() -> 0");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxStaGetDebugRxPacketFates:
        case kTxStaGetDebugTxPacketFates: {
            LOGI("IWifiStaIface packet fates tx %u -> []", code);
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        }
        case kTxStaGetFactoryMacAddress: {
            // Not modelled (byte[6] fixed array layout): error -> framework null.
            LOGI("IWifiStaIface.getFactoryMacAddress() -> ERROR_NOT_SUPPORTED");
            return replyServiceError(out, kStatusErrorNotSupported);
        }
        case kTxStaGetLinkLayerStats:
        case kTxStaGetApfPacketFilterCapabilities:
        case kTxStaGetBackgroundScanCapabilities:
        case kTxStaGetRoamingCapabilities: {
            LOGI("IWifiStaIface optional get tx %u -> ERROR_NOT_SUPPORTED", code);
            return replyServiceError(out, kStatusErrorNotSupported);
        }
        case kTxStaReadApfPacketFilterData: {
            static const int8_t kEmpty = 0;
            LOGI("IWifiStaIface.readApfPacketFilterData() -> []");
            replyOk(out);
            AParcel_writeByteArray(out, &kEmpty, 0);
            return STATUS_OK;
        }
        case kTxStaRegisterEventCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) != STATUS_OK || cb == nullptr) {
                LOGW("IWifiStaIface.registerEventCallback: null callback");
                return replyServiceError(out, kStatusErrorNotAvailable);
            }
            storeCb(g.staCb, cb, gStaCbClass, "IWifiStaIface.registerEventCallback");
            LOGI("IWifiStaIface.registerEventCallback(%p)", static_cast<void*>(cb));
            return replyOk(out);
        }
        case kTxStaSetScanMode:
        case kTxStaEnableLinkLayerStatsCollection:
        case kTxStaDisableLinkLayerStatsCollection:
        case kTxStaConfigureRoaming:
        case kTxStaEnableNdOffload:
        case kTxStaInstallApfPacketFilter:
        case kTxStaSetMacAddress:
        case kTxStaSetRoamingState:
        case kTxStaStartBackgroundScan:
        case kTxStaStartDebugPacketFateMonitoring:
        case kTxStaStartRssiMonitoring:
        case kTxStaStartSendingKeepAlivePackets:
        case kTxStaStopBackgroundScan:
        case kTxStaStopRssiMonitoring:
        case kTxStaStopSendingKeepAlivePackets:
        case kTxStaSetDtimMultiplier: {
            LOGI("IWifiStaIface tx %u -> ok", code);
            return replyOk(out);
        }
        case kMetaGetInterfaceVersion: {
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        }
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IWifiStaIface unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

// ---------------------------------------------------------------------------
// wificond mock mode (argv[1] == "wificond"): registers the platform AIDL
// service "wifinl80211" (android.net.wifi.nl80211.IWificond), which the real
// wificond registers at boot. Stop the real one first:
//   setprop ctl.stop wificond
// AIDL: system/connectivity/wificond/aidl/android/net/wifi/nl80211 @ android14-release.
// Framework client: WifiNl80211Manager (frameworks/base/wifi/java). Setup flow
// (setupInterfaceForClientMode): registerWificondEventCallback(cb) ->
// createClientInterface("wlan0") -> IClientInterface.getWifiScannerImpl() ->
// IWifiScannerImpl.subscribeScanEvents(IScanEvent) / subscribePnoScanEvents().
// Scan results are Java Parcelables (NativeScanResult.writeToParcel):
//   byte[] ssid, byte[] bssid, byte[] infoElement, int frequency,
//   int signalMbm, long tsf, int capability, int associated,
//   TypedList<RadioChainInfo>{int id, int level}
// Returned as NativeScanResult[] with a leading present int per element.
// On scan()/scanRequest() the mock later fires IScanEvent.OnScanResultReady()
// (oneway, code 1) so the framework fetches getScanResults().
// ---------------------------------------------------------------------------

constexpr const char* kIWificondDescriptor = "android.net.wifi.nl80211.IWificond";
constexpr const char* kClientIfDescriptor = "android.net.wifi.nl80211.IClientInterface";
constexpr const char* kScannerDescriptor = "android.net.wifi.nl80211.IWifiScannerImpl";
constexpr const char* kIWificondCbDescriptor = "android.net.wifi.nl80211.IWificondEventCallback";
constexpr const char* kScanEventDescriptor = "android.net.wifi.nl80211.IScanEvent";
constexpr const char* kPnoScanEventDescriptor = "android.net.wifi.nl80211.IPnoScanEvent";
constexpr const char* kIfaceCbDescriptor = "android.net.wifi.nl80211.IInterfaceEventCallback";
constexpr const char* kWificondServiceName = "wifinl80211";

// android14-release wificond AIDL method ids = FIRST_CALL_TRANSACTION(1) + index.
enum : transaction_code_t {
    // IWificond
    kTxWcCreateApInterface = 1,           // IApInterface createApInterface(String)
    kTxWcCreateClientInterface = 2,       // IClientInterface createClientInterface(String)
    kTxWcTearDownApInterface = 3,         // boolean tearDownApInterface(String)
    kTxWcTearDownClientInterface = 4,     // boolean tearDownClientInterface(String)
    kTxWcTearDownInterfaces = 5,          // void tearDownInterfaces()
    kTxWcGetClientInterfaces = 6,         // List<IBinder> GetClientInterfaces()
    kTxWcGetApInterfaces = 7,             // List<IBinder> GetApInterfaces()
    kTxWcGetAvailable2gChannels = 8,      // int[] getAvailable2gChannels()
    kTxWcGetAvailable5gNonDFSChannels = 9,
    kTxWcGetAvailableDFSChannels = 10,
    kTxWcGetAvailable6gChannels = 11,
    kTxWcGetAvailable60gChannels = 12,
    kTxWcRegisterCallback = 13,           // oneway RegisterCallback(IInterfaceEventCallback)
    kTxWcUnregisterCallback = 14,         // oneway UnregisterCallback(IInterfaceEventCallback)
    kTxWcRegisterWificondEventCallback = 15,    // oneway registerWificondEventCallback(IWificondEventCallback)
    kTxWcUnregisterWificondEventCallback = 16,  // oneway unregisterWificondEventCallback(...)
    kTxWcGetDeviceWiphyCapabilities = 17, // DeviceWiphyCapabilities getDeviceWiphyCapabilities(String)
    kTxWcNotifyCountryCodeChanged = 18,   // oneway notifyCountryCodeChanged()

    // IClientInterface
    kTxCiGetPacketCounters = 1,           // int[] getPacketCounters()
    kTxCiSignalPoll = 2,                  // int[] signalPoll()
    kTxCiGetMacAddress = 3,               // byte[] getMacAddress()
    kTxCiGetInterfaceName = 4,            // String getInterfaceName()
    kTxCiGetWifiScannerImpl = 5,          // IWifiScannerImpl getWifiScannerImpl()
    kTxCiSendMgmtFrame = 6,               // oneway SendMgmtFrame(byte[], ISendMgmtFrameEvent, int)

    // IWifiScannerImpl
    kTxScGetScanResults = 1,              // NativeScanResult[] getScanResults()
    kTxScGetPnoScanResults = 2,           // NativeScanResult[] getPnoScanResults()
    kTxScGetMaxSsidsPerScan = 3,          // int getMaxSsidsPerScan()
    kTxScScan = 4,                        // boolean scan(in SingleScanSettings)
    kTxScScanRequest = 5,                 // int scanRequest(in SingleScanSettings) (0 = SUCCESS)
    kTxScSubscribeScanEvents = 6,         // oneway subscribeScanEvents(IScanEvent)
    kTxScUnsubscribeScanEvents = 7,       // oneway unsubscribeScanEvents()
    kTxScSubscribePnoScanEvents = 8,      // oneway subscribePnoScanEvents(IPnoScanEvent)
    kTxScUnsubscribePnoScanEvents = 9,    // oneway unsubscribePnoScanEvents()
    kTxScStartPnoScan = 10,               // boolean startPnoScan(in PnoSettings)
    kTxScStopPnoScan = 11,                // boolean stopPnoScan()
    kTxScAbortScan = 12,                  // void abortScan()

    // IScanEvent (oneway, called by the mock)
    kTxEvOnScanResultReady = 1,           // oneway OnScanResultReady()
};

struct WificondState {
    std::mutex lock;
    AIBinder* wificondCb = nullptr;   // IWificondEventCallback
    AIBinder* scanCb = nullptr;       // IScanEvent
    AIBinder* pnoCb = nullptr;        // IPnoScanEvent
    AIBinder* wificond = nullptr;     // IWificond binder (owned)
    AIBinder* client = nullptr;       // IClientInterface binder (owned)
    AIBinder* scanner = nullptr;      // IWifiScannerImpl binder (owned)
    bool haveClient = false;
    int32_t scanCount = 0;
};

WificondState wc;
AIBinder_Class* gWcCbClass = nullptr;
AIBinder_Class* gScanCbClass = nullptr;
AIBinder_Class* gPnoCbClass = nullptr;
AIBinder_Class* gIfaceCbClass = nullptr;

// NativeScanResult[] with one fake open AP ("ZeloDroid-Lab", WPA2-less, ch 6).
void writeFakeScanResults(AParcel* out) {
    static const char kSsid[] = "ZeloDroid-Lab";
    static const int8_t kBssid[6] = {0x02, 0x1c, (int8_t)0x8a, 0x11, 0x22, 0x33};
    // Minimal RSN IE (WPA2-PSK CCMP, group CCMP, 1 pairwise, PSK AKM) so that
    // the framework classifies the AP as WPA2.
    static const int8_t kRsnIe[] = {
        0x30, 0x14,              // id 48 (RSN), len 20
        0x01, 0x00,              // version 1
        0x00, 0x0f, (int8_t)0xac, 0x04,  // group cipher: CCMP
        0x01, 0x00,              // pairwise count 1
        0x00, 0x0f, (int8_t)0xac, 0x04,  // pairwise: CCMP
        0x01, 0x00,              // AKM count 1
        0x00, 0x0f, (int8_t)0xac, 0x02,  // AKM: PSK
        0x00, 0x00,              // RSN capabilities
    };
    AParcel_writeInt32(out, 1);         // NativeScanResult[] count
    AParcel_writeInt32(out, 1);         // present (readTypedObject)
    AParcel_writeByteArray(out, reinterpret_cast<const int8_t*>(kSsid),
                           static_cast<int32_t>(sizeof(kSsid) - 1));  // ssid
    AParcel_writeByteArray(out, kBssid, 6);                            // bssid
    AParcel_writeByteArray(out, kRsnIe, static_cast<int32_t>(sizeof(kRsnIe)));  // infoElement
    AParcel_writeInt32(out, 2437);      // frequency (ch 6)
    AParcel_writeInt32(out, -4200);     // signalMbm (-42 dBm)
    // tsf: microseconds on CLOCK_MONOTONIC. WificondScannerImpl.pollLatestScanData
    // drops results whose timestamp < scan start (startTimeNanos / 1000), so a
    // fixed value is "Filtering out 1 scan results" (lab run 52750110750).
    struct timespec now {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t tsfUsec =
            static_cast<int64_t>(now.tv_sec) * 1000000LL + static_cast<int64_t>(now.tv_nsec / 1000);
    AParcel_writeInt64(out, tsfUsec);  // tsf
    AParcel_writeInt32(out, 0x0431);    // capability (ESS + Privacy + ShortSlot + ShortPreamble)
    AParcel_writeInt32(out, 0);         // associated
    AParcel_writeInt32(out, 0);         // radioChainInfos (TypedList<RadioChainInfo>) count = 0
}

void fireScanResultReady() {
    AIBinder* cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(wc.lock);
        cb = wc.scanCb;
        if (cb != nullptr) AIBinder_incStrong(cb);
    }
    if (cb == nullptr) { LOGI("scan: no IScanEvent subscriber"); return; }
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        AParcel* out = nullptr;
        LOGI("-> IScanEvent.OnScanResultReady()");
        binder_status_t ret = AIBinder_transact(cb, kTxEvOnScanResultReady, &in, &out, 1 /* ONEWAY */);
        if (out != nullptr) AParcel_delete(out);
        if (ret != STATUS_OK) LOGW("OnScanResultReady transact failed: %d", ret);
    }
    AIBinder_decStrong(cb);
}

void scheduleScanResultReady(const char* what) {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        fireScanResultReady();
    }).detach();
    LOGI("scan requested (%s) -> SUCCESS, OnScanResultReady in 800ms", what);
}

binder_status_t wificondOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* in,
                                   AParcel* out) {
    (void)in;
    switch (code) {
        case kTxWcCreateApInterface:
            LOGW("IWificond.createApInterface() -> null (unsupported)");
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxWcCreateClientInterface: {
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                wc.haveClient = true;
            }
            LOGI("IWificond.createClientInterface(wlan0) -> IClientInterface");
            replyOk(out);
            AParcel_writeStrongBinder(out, wc.client);
            return STATUS_OK;
        }
        case kTxWcTearDownApInterface:
            LOGI("IWificond.tearDownApInterface() -> false");
            replyOk(out);
            AParcel_writeBool(out, false);
            return STATUS_OK;
        case kTxWcTearDownClientInterface: {
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                wc.haveClient = false;
            }
            LOGI("IWificond.tearDownClientInterface(wlan0) -> true");
            replyOk(out);
            AParcel_writeBool(out, true);
            return STATUS_OK;
        }
        case kTxWcTearDownInterfaces: {
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                wc.haveClient = false;
            }
            LOGI("IWificond.tearDownInterfaces()");
            return replyOk(out);
        }
        case kTxWcGetClientInterfaces: {
            bool have;
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                have = wc.haveClient;
            }
            LOGI("IWificond.GetClientInterfaces() -> %d", have ? 1 : 0);
            replyOk(out);
            AParcel_writeInt32(out, have ? 1 : 0);
            if (have) AParcel_writeStrongBinder(out, wc.client);
            return STATUS_OK;
        }
        case kTxWcGetApInterfaces:
            LOGI("IWificond.GetApInterfaces() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        case kTxWcGetAvailable2gChannels: {
            LOGI("IWificond.getAvailable2gChannels() -> [2412,2437,2462]");
            replyOk(out);
            writeIntArray(out, {2412, 2437, 2462});
            return STATUS_OK;
        }
        case kTxWcGetAvailable5gNonDFSChannels: {
            LOGI("IWificond.getAvailable5gNonDFSChannels() -> 9 ch");
            replyOk(out);
            writeIntArray(out, {5180, 5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825});
            return STATUS_OK;
        }
        case kTxWcGetAvailableDFSChannels: {
            LOGI("IWificond.getAvailableDFSChannels() -> 13 ch");
            replyOk(out);
            writeIntArray(out, {5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560, 5580, 5600,
                                5620, 5640, 5660});
            return STATUS_OK;
        }
        case kTxWcGetAvailable6gChannels:
            LOGI("IWificond.getAvailable6gChannels() -> []");
            replyOk(out);
            writeIntArray(out, {});
            return STATUS_OK;
        case kTxWcGetAvailable60gChannels:
            LOGI("IWificond.getAvailable60gChannels() -> []");
            replyOk(out);
            writeIntArray(out, {});
            return STATUS_OK;
        case kTxWcRegisterCallback:
            LOGI("IWificond.RegisterCallback()");
            return replyOk(out);
        case kTxWcUnregisterCallback:
            LOGI("IWificond.UnregisterCallback()");
            return replyOk(out);
        case kTxWcRegisterWificondEventCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(wc.wificondCb, cb, gWcCbClass, "registerWificondEventCallback");
            }
            LOGI("IWificond.registerWificondEventCallback()");
            return replyOk(out);
        }
        case kTxWcUnregisterWificondEventCallback:
            LOGI("IWificond.unregisterWificondEventCallback()");
            return replyOk(out);
        case kTxWcGetDeviceWiphyCapabilities: {
            // DeviceWiphyCapabilities.writeToParcel: 7 booleans + 2 ints.
            LOGI("IWificond.getDeviceWiphyCapabilities() -> {n,ac,2x2}");
            replyOk(out);
            AParcel_writeInt32(out, 1);      // present (readTypedObject)
            AParcel_writeBool(out, true);    // m80211nSupported
            AParcel_writeBool(out, true);    // m80211acSupported
            AParcel_writeBool(out, false);   // m80211axSupported
            AParcel_writeBool(out, false);   // m80211beSupported
            AParcel_writeBool(out, false);   // mChannelWidth160MhzSupported
            AParcel_writeBool(out, false);   // mChannelWidth80p80MhzSupported
            AParcel_writeBool(out, false);   // mChannelWidth320MhzSupported
            AParcel_writeInt32(out, 2);      // mMaxNumberTxSpatialStreams
            AParcel_writeInt32(out, 2);      // mMaxNumberRxSpatialStreams
            return STATUS_OK;
        }
        case kTxWcNotifyCountryCodeChanged:
            LOGI("IWificond.notifyCountryCodeChanged()");
            return replyOk(out);
        case kMetaGetInterfaceVersion:
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IWificond unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

binder_status_t clientOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* /*in*/,
                                 AParcel* out) {
    switch (code) {
        case kTxCiGetPacketCounters: {
            LOGI("IClientInterface.getPacketCounters() -> [0,0]");
            replyOk(out);
            writeIntArray(out, {0, 0});
            return STATUS_OK;
        }
        case kTxCiSignalPoll: {
            // [currentRssiDbm, txBitrateKbps, frequencyMhz, rxBitrateKbps]
            LOGI("IClientInterface.signalPoll() -> [-50,433,2437,433]");
            replyOk(out);
            writeIntArray(out, {-50, 433, 2437, 433});
            return STATUS_OK;
        }
        case kTxCiGetMacAddress: {
            static const int8_t kMac[6] = {0x02, 0x1c, (int8_t)0x8a, 0x11, 0x22, 0x33};
            LOGI("IClientInterface.getMacAddress() -> 02:1c:8a:11:22:33");
            replyOk(out);
            AParcel_writeByteArray(out, kMac, 6);
            return STATUS_OK;
        }
        case kTxCiGetInterfaceName:
            LOGI("IClientInterface.getInterfaceName() -> wlan0");
            replyOk(out);
            AParcel_writeString(out, "wlan0", 5);
            return STATUS_OK;
        case kTxCiGetWifiScannerImpl:
            LOGI("IClientInterface.getWifiScannerImpl() -> IWifiScannerImpl");
            replyOk(out);
            AParcel_writeStrongBinder(out, wc.scanner);
            return STATUS_OK;
        case kTxCiSendMgmtFrame:
            LOGI("IClientInterface.SendMgmtFrame() -> ignored");
            return replyOk(out);
        case kMetaGetInterfaceVersion:
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IClientInterface unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

binder_status_t scannerOnTransact(AIBinder* /*binder*/, transaction_code_t code,
                                  const AParcel* in, AParcel* out) {
    switch (code) {
        case kTxScGetScanResults: {
            LOGI("IWifiScannerImpl.getScanResults() -> 1 fake AP (ZeloDroid-Lab, ch6, WPA2, -42dBm)");
            replyOk(out);
            writeFakeScanResults(out);
            return STATUS_OK;
        }
        case kTxScGetPnoScanResults:
            LOGI("IWifiScannerImpl.getPnoScanResults() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        case kTxScGetMaxSsidsPerScan:
            LOGI("IWifiScannerImpl.getMaxSsidsPerScan() -> 16");
            replyOk(out);
            AParcel_writeInt32(out, 16);
            return STATUS_OK;
        case kTxScScan: {
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                wc.scanCount++;
            }
            replyOk(out);
            AParcel_writeBool(out, true);
            scheduleScanResultReady("scan");
            return STATUS_OK;
        }
        case kTxScScanRequest: {
            {
                std::lock_guard<std::mutex> lock(wc.lock);
                wc.scanCount++;
            }
            replyOk(out);
            AParcel_writeInt32(out, 0);  // SCAN_STATUS_SUCCESS
            scheduleScanResultReady("scanRequest");
            return STATUS_OK;
        }
        case kTxScSubscribeScanEvents: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(wc.scanCb, cb, gScanCbClass, "subscribeScanEvents");
            }
            LOGI("IWifiScannerImpl.subscribeScanEvents()");
            return replyOk(out);
        }
        case kTxScUnsubscribeScanEvents:
            LOGI("IWifiScannerImpl.unsubscribeScanEvents()");
            return replyOk(out);
        case kTxScSubscribePnoScanEvents: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(wc.pnoCb, cb, gPnoCbClass, "subscribePnoScanEvents");
            }
            LOGI("IWifiScannerImpl.subscribePnoScanEvents()");
            return replyOk(out);
        }
        case kTxScUnsubscribePnoScanEvents:
            LOGI("IWifiScannerImpl.unsubscribePnoScanEvents()");
            return replyOk(out);
        case kTxScStartPnoScan:
            LOGI("IWifiScannerImpl.startPnoScan() -> false");
            replyOk(out);
            AParcel_writeBool(out, false);
            return STATUS_OK;
        case kTxScStopPnoScan:
            LOGI("IWifiScannerImpl.stopPnoScan() -> true");
            replyOk(out);
            AParcel_writeBool(out, true);
            return STATUS_OK;
        case kTxScAbortScan:
            LOGI("IWifiScannerImpl.abortScan()");
            return replyOk(out);
        case kMetaGetInterfaceVersion:
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("IWifiScannerImpl unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

// ---------------------------------------------------------------------------
// supplicant mock mode (argv[1] == "supplicant"): registers the VINTF-stable
// AIDL service "android.hardware.wifi.supplicant.ISupplicant/default", which
// the framework's SupplicantStaIfaceHalAidlImpl.initialize() checks via
// ServiceManager.isDeclared("android.hardware.wifi.supplicant.ISupplicant/default")
// (needs the VINTF fragment zelodroid-supplicant.xml:
//   <hal format="aidl"><name>android.hardware.wifi.supplicant</name>
//   <fqname>ISupplicant/default</fqname></hal>).
// Flow (android14-release packages/modules/Wifi):
//   startDaemon(): waitForDeclaredService -> getInterfaceVersion() -> returns 1
//     (v1 keeps the framework away from v2+ only calls) -> linkToDeath ->
//     setDebugParams(level, showTimestamp, showKeys)  [ISupplicant #12]
//   setupIface("wlan0"): addStaInterface("wlan0") [#2] -> ISupplicantStaIface,
//     registerCallback(ISupplicantStaIfaceCallback) [#29]; then the framework
//     calls getKeyMgmtCapabilities/getWpaDriverCapabilities/getMacAddress/
//     listNetworks, setPowerSave/setExternalSim/setSuspendModeEnabled/
//     setBtCoexistence*/enableAutoReconnect/setQosPolicyFeatureEnabled,
//     rx filter add/remove/start/stop and ISupplicant.setConcurrencyPriority.
//   After registerCallback the mock fires ISupplicantStaIfaceCallback
//     .onStateChanged(DISCONNECTED, ...) (code 24; the state enum is
//     int-backed, DISCONNECTED = 0) so WifiMonitor sees a supplicant state.
// AIDL: hardware/interfaces/wifi/supplicant/aidl @ android14-release
//   (method ids = 1 + declaration index; copies in aidl-ref/supplicant-*.aidl).
//   ISupplicant: 14 methods, ISupplicantStaIface: 64 methods.
// ---------------------------------------------------------------------------

constexpr const char* kISupplicantDescriptor = "android.hardware.wifi.supplicant.ISupplicant";
constexpr const char* kSuppStaDescriptor = "android.hardware.wifi.supplicant.ISupplicantStaIface";
constexpr const char* kSuppStaCbDescriptor =
        "android.hardware.wifi.supplicant.ISupplicantStaIfaceCallback";
constexpr const char* kSuppCbDescriptor = "android.hardware.wifi.supplicant.ISupplicantCallback";
constexpr const char* kNonStdCertCbDescriptor =
        "android.hardware.wifi.supplicant.INonStandardCertCallback";
constexpr const char* kSupplicantServiceName =
        "android.hardware.wifi.supplicant.ISupplicant/default";

enum : transaction_code_t {
    // ISupplicant
    kTxSupAddP2pInterface = 1,          // ISupplicantP2pIface addP2pInterface(String)
    kTxSupAddStaInterface = 2,          // ISupplicantStaIface addStaInterface(String)
    kTxSupGetDebugLevel = 3,            // int getDebugLevel()
    kTxSupGetP2pInterface = 4,          // ISupplicantP2pIface getP2pInterface(String)
    kTxSupGetStaInterface = 5,          // ISupplicantStaIface getStaInterface(String)
    kTxSupIsDebugShowKeysEnabled = 6,   // boolean isDebugShowKeysEnabled()
    kTxSupIsDebugShowTimestampEnabled = 7,  // boolean isDebugShowTimestampEnabled()
    kTxSupListInterfaces = 8,           // IfaceInfo[] listInterfaces()
    kTxSupRegisterCallback = 9,         // void registerCallback(ISupplicantCallback)
    kTxSupRemoveInterface = 10,         // void removeInterface(IfaceInfo)
    kTxSupSetConcurrencyPriority = 11,  // void setConcurrencyPriority(IfaceType)
    kTxSupSetDebugParams = 12,          // void setDebugParams(DebugLevel, boolean, boolean)
    kTxSupTerminate = 13,               // oneway void terminate()
    kTxSupRegisterNonStandardCertCallback = 14,  // void registerNonStandardCertCallback(...)

    // ISupplicantStaIface
    kTxSfAddDppPeerUri = 1,             // int addDppPeerUri(String)
    kTxSfAddExtRadioWork = 2,           // int addExtRadioWork(String, int, int)
    kTxSfAddNetwork = 3,                // ISupplicantStaNetwork addNetwork()
    kTxSfAddRxFilter = 4,               // void addRxFilter(RxFilterType)
    kTxSfCancelWps = 5,                 // void cancelWps()
    kTxSfDisconnect = 6,                // void disconnect()
    kTxSfEnableAutoReconnect = 7,       // void enableAutoReconnect(boolean)
    kTxSfFilsHlpAddRequest = 8,         // void filsHlpAddRequest(byte[], byte[])
    kTxSfFilsHlpFlushRequest = 9,       // void filsHlpFlushRequest()
    kTxSfGenerateDppBootstrapInfoForResponder = 10,
    kTxSfGenerateSelfDppConfiguration = 11,  // void (String, byte[])
    kTxSfGetConnectionCapabilities = 12,     // ConnectionCapabilities
    kTxSfGetConnectionMloLinksInfo = 13,     // MloLinksInfo
    kTxSfGetKeyMgmtCapabilities = 14,   // int getKeyMgmtCapabilities()
    kTxSfGetMacAddress = 15,            // byte[] getMacAddress()
    kTxSfGetName = 16,                  // String getName()
    kTxSfGetNetwork = 17,               // ISupplicantStaNetwork getNetwork(int)
    kTxSfGetType = 18,                  // IfaceType getType()
    kTxSfGetWpaDriverCapabilities = 19, // int getWpaDriverCapabilities()
    kTxSfInitiateAnqpQuery = 20,        // void (byte[], int[], String[], String[])
    kTxSfInitiateHs20IconQuery = 21,    // void (byte[], String)
    kTxSfInitiateTdlsDiscover = 22,     // void (byte[])
    kTxSfInitiateTdlsSetup = 23,        // void (byte[])
    kTxSfInitiateTdlsTeardown = 24,     // void (byte[])
    kTxSfInitiateVenueUrlAnqpQuery = 25,  // void (byte[])
    kTxSfListNetworks = 26,             // int[] listNetworks()
    kTxSfReassociate = 27,              // void reassociate()
    kTxSfReconnect = 28,                // void reconnect()
    kTxSfRegisterCallback = 29,         // void registerCallback(ISupplicantStaIfaceCallback)
    kTxSfSetQosPolicyFeatureEnabled = 30,  // void (boolean)
    kTxSfSendQosPolicyResponse = 31,    // void (int, boolean, QosPolicyData[])
    kTxSfRemoveAllQosPolicies = 32,     // void removeAllQosPolicies()
    kTxSfRemoveDppUri = 33,             // void removeDppUri(int)
    kTxSfRemoveExtRadioWork = 34,       // void removeExtRadioWork(int)
    kTxSfRemoveNetwork = 35,            // void removeNetwork(int)
    kTxSfRemoveRxFilter = 36,           // void removeRxFilter(RxFilterType)
    kTxSfSetBtCoexistenceMode = 37,     // void setBtCoexistenceMode(BtCoexistenceMode)
    kTxSfSetBluetoothCoexistenceScanModeEnabled = 38,  // void (boolean)
    kTxSfSetCountryCode = 39,           // void setCountryCode(byte[])
    kTxSfSetExternalSim = 40,           // void setExternalSim(boolean)
    kTxSfSetMboCellularDataStatus = 41, // void setMboCellularDataStatus(boolean)
    kTxSfSetPowerSave = 42,             // void setPowerSave(boolean)
    kTxSfSetSuspendModeEnabled = 43,    // void setSuspendModeEnabled(boolean)
    kTxSfSetWpsConfigMethods = 44,      // void setWpsConfigMethods(WpsConfigMethods)
    kTxSfSetWpsDeviceName = 45,         // void setWpsDeviceName(String)
    kTxSfSetWpsDeviceType = 46,         // void setWpsDeviceType(byte[])
    kTxSfSetWpsManufacturer = 47,       // void setWpsManufacturer(String)
    kTxSfSetWpsModelName = 48,          // void setWpsModelName(String)
    kTxSfSetWpsModelNumber = 49,        // void setWpsModelNumber(String)
    kTxSfSetWpsSerialNumber = 50,       // void setWpsSerialNumber(String)
    kTxSfStartDppConfiguratorInitiator = 51,  // byte[] (...)
    kTxSfStartDppEnrolleeInitiator = 52,      // void (int, int)
    kTxSfStartDppEnrolleeResponder = 53,      // void (int)
    kTxSfStartRxFilter = 54,            // void startRxFilter()
    kTxSfStartWpsPbc = 55,              // void startWpsPbc(byte[])
    kTxSfStartWpsPinDisplay = 56,       // String startWpsPinDisplay(byte[])
    kTxSfStartWpsPinKeypad = 57,        // void startWpsPinKeypad(String)
    kTxSfStartWpsRegistrar = 58,        // void startWpsRegistrar(byte[], String)
    kTxSfStopDppInitiator = 59,         // void stopDppInitiator()
    kTxSfStopDppResponder = 60,         // void stopDppResponder(int)
    kTxSfStopRxFilter = 61,             // void stopRxFilter()
    kTxSfGetSignalPollResults = 62,     // SignalPollResult[] getSignalPollResults()
    kTxSfAddQosPolicyRequestForScs = 63,   // QosPolicyScsRequestStatus[] (...)
    kTxSfRemoveQosPolicyForScs = 64,    // QosPolicyScsRequestStatus[] (byte[])

    // ISupplicantStaIfaceCallback (oneway, called by the mock; v1 method)
    kTxSfCbOnStateChanged = 24,         // void onStateChanged(StaIfaceCallbackState,
                                        //      byte[] bssid, int id, byte[] ssid, boolean)
};

struct SupplicantState {
    std::mutex lock;
    AIBinder* suppCb = nullptr;     // ISupplicantCallback
    AIBinder* staCb = nullptr;      // ISupplicantStaIfaceCallback
    AIBinder* certCb = nullptr;     // INonStandardCertCallback
    AIBinder* supplicant = nullptr; // ISupplicant binder (owned)
    AIBinder* sta = nullptr;        // ISupplicantStaIface binder (owned)
};

SupplicantState sp;
AIBinder_Class* gSuppCbClass = nullptr;
AIBinder_Class* gSuppStaCbClass = nullptr;
AIBinder_Class* gSuppCertCbClass = nullptr;

// Defined after the wificond mode below (shared by all callback classes).
void* onCreate(void* args);
void onDestroy(void* /*userdata*/);
binder_status_t unexpectedCbTransact(AIBinder* /*binder*/, transaction_code_t code,
                                     const AParcel* /*in*/, AParcel* /*out*/);

// Fire ISupplicantStaIfaceCallback.onStateChanged(state, bssid, id=-1, ssid=[], false)
// (oneway). Default arg = 0 = StaIfaceCallbackState.DISCONNECTED (int-backed).
void fireSupplicantState(int32_t state, const char* stateName) {
    AIBinder* cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(sp.lock);
        cb = sp.staCb;
        if (cb != nullptr) AIBinder_incStrong(cb);
    }
    if (cb == nullptr) { LOGI("supplicant: no ISupplicantStaIfaceCallback registered"); return; }
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) == STATUS_OK) {
        static const int8_t kBssid[6] = {0, 0, 0, 0, 0, 0};
        AParcel_writeInt32(in, state);              // StaIfaceCallbackState (int)
        AParcel_writeByteArray(in, kBssid, 6);      // bssid (zeroed: not network specific)
        AParcel_writeInt32(in, -1);                 // network id (invalid)
        AParcel_writeByteArray(in, kBssid, 0);      // ssid = empty
        AParcel_writeBool(in, false);               // filsHlpSent
        AParcel* out = nullptr;
        LOGI("-> ISupplicantStaIfaceCallback.onStateChanged(%s)", stateName);
        binder_status_t ret = AIBinder_transact(cb, kTxSfCbOnStateChanged, &in, &out,
                                                1 /* ONEWAY */);
        if (out != nullptr) AParcel_delete(out);
        if (ret != STATUS_OK) LOGW("onStateChanged transact failed: %d", ret);
    }
    AIBinder_decStrong(cb);
}

binder_status_t supplicantOnTransact(AIBinder* /*binder*/, transaction_code_t code,
                                     const AParcel* in, AParcel* out) {
    switch (code) {
        case kTxSupAddP2pInterface:
            LOGI("ISupplicant.addP2pInterface() -> null");
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxSupAddStaInterface:
            LOGI("ISupplicant.addStaInterface(wlan0) -> ISupplicantStaIface");
            replyOk(out);
            AParcel_writeStrongBinder(out, sp.sta);
            return STATUS_OK;
        case kTxSupGetDebugLevel:
            LOGI("ISupplicant.getDebugLevel() -> INFO(3)");
            replyOk(out);
            AParcel_writeInt32(out, 3);
            return STATUS_OK;
        case kTxSupGetP2pInterface:
            LOGI("ISupplicant.getP2pInterface() -> null");
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxSupGetStaInterface:
            LOGI("ISupplicant.getStaInterface(wlan0) -> ISupplicantStaIface");
            replyOk(out);
            AParcel_writeStrongBinder(out, sp.sta);
            return STATUS_OK;
        case kTxSupIsDebugShowKeysEnabled:
        case kTxSupIsDebugShowTimestampEnabled:
            replyOk(out);
            AParcel_writeBool(out, false);
            return STATUS_OK;
        case kTxSupListInterfaces: {
            // IfaceInfo[]: count 1, present 1, size 24, type STA(0), "wlan0"
            LOGI("ISupplicant.listInterfaces() -> [STA wlan0]");
            replyOk(out);
            AParcel_writeInt32(out, 1);
            AParcel_writeInt32(out, 1);
            AParcel_writeInt32(out, 24);
            AParcel_writeInt32(out, 0);
            AParcel_writeString(out, "wlan0", 5);
            return STATUS_OK;
        }
        case kTxSupRegisterCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(sp.suppCb, cb, gSuppCbClass, "ISupplicant.registerCallback");
            }
            LOGI("ISupplicant.registerCallback()");
            return replyOk(out);
        }
        case kTxSupRemoveInterface:
            LOGI("ISupplicant.removeInterface()");
            return replyOk(out);
        case kTxSupSetConcurrencyPriority:
            LOGI("ISupplicant.setConcurrencyPriority(STA)");
            return replyOk(out);
        case kTxSupSetDebugParams:
            LOGI("ISupplicant.setDebugParams()");
            return replyOk(out);
        case kTxSupTerminate:
            LOGI("ISupplicant.terminate() (mock stays registered)");
            return replyOk(out);
        case kTxSupRegisterNonStandardCertCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(sp.certCb, cb, gSuppCertCbClass, "registerNonStandardCertCallback");
            }
            LOGI("ISupplicant.registerNonStandardCertCallback()");
            return replyOk(out);
        }
        case kMetaGetInterfaceVersion:
            replyOk(out);
            AParcel_writeInt32(out, 1);  // v1: framework skips v2+ only calls
            return STATUS_OK;
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("ISupplicant unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

binder_status_t suppStaOnTransact(AIBinder* /*binder*/, transaction_code_t code,
                                  const AParcel* in, AParcel* out) {
    switch (code) {
        case kTxSfAddDppPeerUri:
            LOGI("ISupplicantStaIface.addDppPeerUri() -> -1");
            replyOk(out);
            AParcel_writeInt32(out, -1);
            return STATUS_OK;
        case kTxSfAddExtRadioWork:
            LOGI("ISupplicantStaIface.addExtRadioWork() -> -1");
            replyOk(out);
            AParcel_writeInt32(out, -1);
            return STATUS_OK;
        case kTxSfAddNetwork:
            LOGI("ISupplicantStaIface.addNetwork() -> null (no network mock)");
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxSfGenerateDppBootstrapInfoForResponder:
            LOGI("ISupplicantStaIface.generateDppBootstrapInfoForResponder() -> null");
            replyOk(out);
            AParcel_writeInt32(out, 0);  // typed parcelable: present=0 -> null
            return STATUS_OK;
        case kTxSfGetConnectionCapabilities:
            // ConnectionCapabilities { WifiTechnology technology;
            //   int channelBandwidth; int maxNumberTxSpatialStreams;
            //   int maxNumberRxSpatialStreams; LegacyMode legacyMode;
            //   boolean apTidToLinkMapNegotiationSupported; }
            // structured parcelable: present(1) + size(28) + 5 ints + bool
            LOGI("ISupplicantStaIface.getConnectionCapabilities() -> {0,0,2,2,0,false}");
            replyOk(out);
            AParcel_writeInt32(out, 1);
            AParcel_writeInt32(out, 28);
            AParcel_writeInt32(out, 0);      // technology
            AParcel_writeInt32(out, 0);      // channelBandwidth
            AParcel_writeInt32(out, 2);      // maxNumberTxSpatialStreams
            AParcel_writeInt32(out, 2);      // maxNumberRxSpatialStreams
            AParcel_writeInt32(out, 0);      // legacyMode
            AParcel_writeBool(out, false);   // apTidToLinkMapNegotiationSupported
            return STATUS_OK;
        case kTxSfGetConnectionMloLinksInfo:
            LOGI("ISupplicantStaIface.getConnectionMloLinksInfo() -> null");
            replyOk(out);
            AParcel_writeInt32(out, 0);  // typed parcelable: present=0 -> null
            return STATUS_OK;
        case kTxSfGetKeyMgmtCapabilities: {
            // WPA_EAP(1<<0) | WPA_PSK(1<<1) | NONE(1<<2) | IEEE8021X(1<<3) |
            // FT_EAP(1<<5) | FT_PSK(1<<6) | WPA_PSK_SHA256(1<<8) |
            // SAE(1<<10) | OWE(1<<22)
            const int32_t kKeyMgmtMask = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3) |
                                         (1 << 5) | (1 << 6) | (1 << 8) | (1 << 10) | (1 << 22);
            LOGI("ISupplicantStaIface.getKeyMgmtCapabilities() -> 0x%x (WPA/WPA2/WPA3-SAE/OWE)",
                 kKeyMgmtMask);
            replyOk(out);
            AParcel_writeInt32(out, kKeyMgmtMask);
            return STATUS_OK;
        }
        case kTxSfGetMacAddress: {
            static const int8_t kMac[6] = {0x02, 0x1c, (int8_t)0x8a, 0x11, 0x22, 0x33};
            LOGI("ISupplicantStaIface.getMacAddress() -> 02:1c:8a:11:22:33");
            replyOk(out);
            AParcel_writeByteArray(out, kMac, 6);
            return STATUS_OK;
        }
        case kTxSfGetName:
            LOGI("ISupplicantStaIface.getName() -> wlan0");
            replyOk(out);
            AParcel_writeString(out, "wlan0", 5);
            return STATUS_OK;
        case kTxSfGetNetwork:
            LOGI("ISupplicantStaIface.getNetwork() -> null");
            replyOk(out);
            AParcel_writeStrongBinder(out, nullptr);
            return STATUS_OK;
        case kTxSfGetType:
            LOGI("ISupplicantStaIface.getType() -> STA(0)");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        case kTxSfGetWpaDriverCapabilities:
            LOGI("ISupplicantStaIface.getWpaDriverCapabilities() -> 0");
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;
        case kTxSfListNetworks:
            LOGI("ISupplicantStaIface.listNetworks() -> []");
            replyOk(out);
            writeIntArray(out, {});
            return STATUS_OK;
        case kTxSfRegisterCallback: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) == STATUS_OK && cb != nullptr) {
                storeCb(sp.staCb, cb, gSuppStaCbClass, "ISupplicantStaIface.registerCallback");
                LOGI("ISupplicantStaIface.registerCallback() (DISCONNECTED in 1500ms)");
                std::thread([] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
                    fireSupplicantState(0, "DISCONNECTED");
                }).detach();
            } else {
                LOGW("ISupplicantStaIface.registerCallback: null callback");
            }
            return replyOk(out);
        }
        case kTxSfStartDppConfiguratorInitiator: {
            static const int8_t kEmpty = 0;
            LOGI("ISupplicantStaIface.startDppConfiguratorInitiator() -> []");
            replyOk(out);
            AParcel_writeByteArray(out, &kEmpty, 0);
            return STATUS_OK;
        }
        case kTxSfStartWpsPinDisplay:
            LOGI("ISupplicantStaIface.startWpsPinDisplay() -> \"\"");
            replyOk(out);
            AParcel_writeString(out, "", 0);
            return STATUS_OK;
        case kTxSfGetSignalPollResults:
            LOGI("ISupplicantStaIface.getSignalPollResults() -> []");
            replyOk(out);
            AParcel_writeInt32(out, 0);  // SignalPollResult[] count
            return STATUS_OK;
        case kTxSfAddQosPolicyRequestForScs:
        case kTxSfRemoveQosPolicyForScs:
            LOGI("ISupplicantStaIface tx %u (QoS SCS) -> []", code);
            replyOk(out);
            AParcel_writeInt32(out, 0);
            return STATUS_OK;

        // void methods: acknowledge with no return value
        case kTxSfAddRxFilter:
        case kTxSfCancelWps:
        case kTxSfDisconnect:
        case kTxSfEnableAutoReconnect:
        case kTxSfFilsHlpAddRequest:
        case kTxSfFilsHlpFlushRequest:
        case kTxSfGenerateSelfDppConfiguration:
        case kTxSfInitiateAnqpQuery:
        case kTxSfInitiateHs20IconQuery:
        case kTxSfInitiateTdlsDiscover:
        case kTxSfInitiateTdlsSetup:
        case kTxSfInitiateTdlsTeardown:
        case kTxSfInitiateVenueUrlAnqpQuery:
        case kTxSfReassociate:
        case kTxSfReconnect:
        case kTxSfSetQosPolicyFeatureEnabled:
        case kTxSfSendQosPolicyResponse:
        case kTxSfRemoveAllQosPolicies:
        case kTxSfRemoveDppUri:
        case kTxSfRemoveExtRadioWork:
        case kTxSfRemoveNetwork:
        case kTxSfRemoveRxFilter:
        case kTxSfSetBtCoexistenceMode:
        case kTxSfSetBluetoothCoexistenceScanModeEnabled:
        case kTxSfSetCountryCode:
        case kTxSfSetExternalSim:
        case kTxSfSetMboCellularDataStatus:
        case kTxSfSetPowerSave:
        case kTxSfSetSuspendModeEnabled:
        case kTxSfSetWpsConfigMethods:
        case kTxSfSetWpsDeviceName:
        case kTxSfSetWpsDeviceType:
        case kTxSfSetWpsManufacturer:
        case kTxSfSetWpsModelName:
        case kTxSfSetWpsModelNumber:
        case kTxSfSetWpsSerialNumber:
        case kTxSfStartDppEnrolleeInitiator:
        case kTxSfStartDppEnrolleeResponder:
        case kTxSfStartRxFilter:
        case kTxSfStartWpsPbc:
        case kTxSfStartWpsPinKeypad:
        case kTxSfStartWpsRegistrar:
        case kTxSfStopDppInitiator:
        case kTxSfStopDppResponder:
        case kTxSfStopRxFilter:
            LOGI("ISupplicantStaIface tx %u -> ok", code);
            return replyOk(out);
        case kMetaGetInterfaceVersion:
            replyOk(out);
            AParcel_writeInt32(out, 1);
            return STATUS_OK;
        case kMetaGetInterfaceHash: {
            static const char kHash[] = "0000000000000000000000000000000000000000";
            replyOk(out);
            AParcel_writeString(out, kHash, static_cast<int32_t>(std::strlen(kHash)));
            return STATUS_OK;
        }
        default:
            LOGW("ISupplicantStaIface unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

int runSupplicantMode() {
    if (freopen("/data/adb/zelodroid/supplicant-mock.log", "a", stderr) == nullptr) {
        // fall back to the inherited stderr
    }
    LOGI("supplicant-mock starting (AIDL %s)", kSupplicantServiceName);
    gSuppCbClass = AIBinder_Class_define(kSuppCbDescriptor, onCreate, onDestroy,
                                         unexpectedCbTransact);
    gSuppStaCbClass = AIBinder_Class_define(kSuppStaCbDescriptor, onCreate, onDestroy,
                                            unexpectedCbTransact);
    gSuppCertCbClass = AIBinder_Class_define(kNonStdCertCbDescriptor, onCreate, onDestroy,
                                             unexpectedCbTransact);
    AIBinder_Class* suppClass = AIBinder_Class_define(kISupplicantDescriptor, onCreate,
                                                      onDestroy, supplicantOnTransact);
    AIBinder_Class* staClass = AIBinder_Class_define(kSuppStaDescriptor, onCreate, onDestroy,
                                                     suppStaOnTransact);
    if (gSuppCbClass == nullptr || gSuppStaCbClass == nullptr || gSuppCertCbClass == nullptr ||
        suppClass == nullptr || staClass == nullptr) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }
    auto setMaxThreads = resolveNdkSymbol<void (*)(uint32_t)>(
        "ABinderProcess_setThreadPoolMaxThreadCount");
    auto startPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_startThreadPool");
    auto joinPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_joinThreadPool");
    auto addService = resolveNdkSymbol<binder_exception_t (*)(AIBinder*, const char*)>(
        "AServiceManager_addService");
    auto markVintf = resolveNdkSymbol<void (*)(AIBinder*)>("AIBinder_markVintfStability");
    if (setMaxThreads == nullptr || startPool == nullptr || joinPool == nullptr ||
        addService == nullptr) {
        LOGE("libbinder_ndk does not export the platform manager/process helpers");
        return 1;
    }
    setMaxThreads(4);
    startPool();

    sp.sta = AIBinder_new(staClass, nullptr);
    sp.supplicant = AIBinder_new(suppClass, nullptr);
    if (sp.sta == nullptr || sp.supplicant == nullptr) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    // The framework client is a platform process: the binders must be
    // VINTF-stable and the service name declared in the device VINTF manifest
    // (zelodroid-supplicant.xml fragment).
    if (markVintf != nullptr) {
        markVintf(sp.sta);
        markVintf(sp.supplicant);
    } else {
        LOGW("AIBinder_markVintfStability missing; the framework cannot call the mock");
    }
    binder_exception_t ex = addService(sp.supplicant, kSupplicantServiceName);
    if (ex != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed: %d", kSupplicantServiceName, ex);
        return 1;
    }
    LOGI("registered %s (%p)", kSupplicantServiceName, static_cast<void*>(sp.supplicant));
    joinPool();
    return 0;
}

void* onCreate(void* args) { return args; }
void onDestroy(void* /*userdata*/) {}
binder_status_t unexpectedCbTransact(AIBinder* /*binder*/, transaction_code_t code,
                                     const AParcel* /*in*/, AParcel* /*out*/) {
    LOGW("unexpected callback transaction %u", code);
    return STATUS_UNKNOWN_TRANSACTION;
}

int runWificondMode() {
    if (freopen("/data/adb/zelodroid/wificond-mock.log", "a", stderr) == nullptr) {
        // fall back to the inherited stderr
    }
    LOGI("wificond-mock starting (AIDL %s)", kWificondServiceName);
    gWcCbClass = AIBinder_Class_define(kIWificondCbDescriptor, onCreate, onDestroy,
                                       unexpectedCbTransact);
    gScanCbClass = AIBinder_Class_define(kScanEventDescriptor, onCreate, onDestroy,
                                         unexpectedCbTransact);
    gPnoCbClass = AIBinder_Class_define(kPnoScanEventDescriptor, onCreate, onDestroy,
                                        unexpectedCbTransact);
    gIfaceCbClass = AIBinder_Class_define(kIfaceCbDescriptor, onCreate, onDestroy,
                                          unexpectedCbTransact);
    AIBinder_Class* wificondClass = AIBinder_Class_define(kIWificondDescriptor, onCreate,
                                                          onDestroy, wificondOnTransact);
    AIBinder_Class* clientClass = AIBinder_Class_define(kClientIfDescriptor, onCreate, onDestroy,
                                                        clientOnTransact);
    AIBinder_Class* scannerClass = AIBinder_Class_define(kScannerDescriptor, onCreate, onDestroy,
                                                         scannerOnTransact);
    if (gWcCbClass == nullptr || gScanCbClass == nullptr || gPnoCbClass == nullptr ||
        gIfaceCbClass == nullptr || wificondClass == nullptr || clientClass == nullptr ||
        scannerClass == nullptr) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }
    auto setMaxThreads = resolveNdkSymbol<void (*)(uint32_t)>(
        "ABinderProcess_setThreadPoolMaxThreadCount");
    auto startPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_startThreadPool");
    auto joinPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_joinThreadPool");
    auto addService = resolveNdkSymbol<binder_exception_t (*)(AIBinder*, const char*)>(
        "AServiceManager_addService");
    if (setMaxThreads == nullptr || startPool == nullptr || joinPool == nullptr ||
        addService == nullptr) {
        LOGE("libbinder_ndk does not export the platform manager/process helpers");
        return 1;
    }
    setMaxThreads(4);
    startPool();

    // Platform service (the real wificond is a platform daemon): no VINTF
    // stability marking, no VINTF fragment needed.
    wc.scanner = AIBinder_new(scannerClass, nullptr);
    wc.client = AIBinder_new(clientClass, nullptr);
    wc.wificond = AIBinder_new(wificondClass, nullptr);
    if (wc.scanner == nullptr || wc.client == nullptr || wc.wificond == nullptr) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    binder_exception_t ex = addService(wc.wificond, kWificondServiceName);
    if (ex != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed: %d (is the real wificond still running?)",
             kWificondServiceName, ex);
        return 1;
    }
    LOGI("registered %s (%p)", kWificondServiceName, static_cast<void*>(wc.wificond));
    joinPool();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "wificond") == 0) {
        return runWificondMode();
    }
    if (argc > 1 && std::strcmp(argv[1], "supplicant") == 0) {
        return runSupplicantMode();
    }
    // Keep a disk copy of every log line (probe reads it from /data).
    if (freopen("/data/adb/zelodroid/wifi-mock.log", "a", stderr) == nullptr) {
        // fall back to the inherited stderr
    }
    LOGI("wifi-mock starting (AIDL %s)", kServiceName);

    gWifiCbClass = AIBinder_Class_define(kIWifiCbDescriptor, onCreate, onDestroy,
                                         unexpectedCbTransact);
    gChipCbClass = AIBinder_Class_define(kChipCbDescriptor, onCreate, onDestroy,
                                         unexpectedCbTransact);
    gStaCbClass = AIBinder_Class_define(kStaCbDescriptor, onCreate, onDestroy,
                                        unexpectedCbTransact);
    AIBinder_Class* wifiClass = AIBinder_Class_define(kIWifiDescriptor, onCreate, onDestroy,
                                                      wifiOnTransact);
    AIBinder_Class* chipClass = AIBinder_Class_define(kChipDescriptor, onCreate, onDestroy,
                                                      chipOnTransact);
    AIBinder_Class* staClass = AIBinder_Class_define(kStaDescriptor, onCreate, onDestroy,
                                                     staOnTransact);
    if (gWifiCbClass == nullptr || gChipCbClass == nullptr || gStaCbClass == nullptr ||
        wifiClass == nullptr || chipClass == nullptr || staClass == nullptr) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }

    auto setMaxThreads = resolveNdkSymbol<void (*)(uint32_t)>(
        "ABinderProcess_setThreadPoolMaxThreadCount");
    auto startPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_startThreadPool");
    auto joinPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_joinThreadPool");
    auto addService = resolveNdkSymbol<binder_exception_t (*)(AIBinder*, const char*)>(
        "AServiceManager_addService");
    auto markVintf = resolveNdkSymbol<void (*)(AIBinder*)>("AIBinder_markVintfStability");
    if (setMaxThreads == nullptr || startPool == nullptr || joinPool == nullptr ||
        addService == nullptr) {
        LOGE("libbinder_ndk does not export the platform manager/process helpers");
        return 1;
    }
    setMaxThreads(4);
    startPool();

    g.sta = AIBinder_new(staClass, nullptr);
    g.chip = AIBinder_new(chipClass, nullptr);
    g.wifi = AIBinder_new(wifiClass, nullptr);
    if (g.sta == nullptr || g.chip == nullptr || g.wifi == nullptr) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    // The framework client is a platform process: it can only transact with a
    // VINTF-stable binder, and servicemanager only accepts a VINTF-stable
    // registration when the name is declared in the device VINTF manifest
    // (zelodroid-wifi.xml fragment).
    if (markVintf != nullptr) {
        markVintf(g.sta);
        markVintf(g.chip);
        markVintf(g.wifi);
    } else {
        LOGW("AIBinder_markVintfStability missing; the framework cannot call the mock");
    }

    binder_exception_t ex = addService(g.wifi, kServiceName);
    if (ex != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed: %d", kServiceName, ex);
        return 1;
    }
    LOGI("registered %s (%p)", kServiceName, static_cast<void*>(g.wifi));
    joinPool();
    return 0;
}
