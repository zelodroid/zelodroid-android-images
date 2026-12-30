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

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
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

void* onCreate(void* args) { return args; }
void onDestroy(void* /*userdata*/) {}
binder_status_t unexpectedCbTransact(AIBinder* /*binder*/, transaction_code_t code,
                                     const AParcel* /*in*/, AParcel* /*out*/) {
    LOGW("unexpected callback transaction %u", code);
    return STATUS_UNKNOWN_TRANSACTION;
}

}  // namespace

int main() {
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
