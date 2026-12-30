// nfc_mock.cpp - minimal android.hardware.nfc AIDL HAL mock for the
// ZeloDroid Android 14 lab (P5: bring the NFC toggle ON).
//
// Why: the golden image ships the AOSP NFC framework app (com.android.nfc /
// NfcNci) and the identity stage declares android.hardware.nfc +
// android.hardware.nfc.any (zelodroid_nfc), but there is no NFC HAL in the
// image. Android 14 libnfc-nci (system/nfc, src/adaptation/NfcAdaptation.cc,
// InitializeHalDeviceContext) looks the HAL up as:
//   1. HIDL android.hardware.nfc@1.2::INfc/default (then 1.1, 1.0) - absent;
//   2. AIDL "android.hardware.nfc.INfc/default" via servicemanager.
// If neither exists, NfcAdaptation LOG_FATAL_IF(mAidlHal == nullptr) aborts
// the com.android.nfc process, so NfcService never reaches STATE_ON.
//
// This mock registers the AIDL service "android.hardware.nfc.INfc/default"
// marked VINTF-stable (the framework client is a platform process; libbinder
// BpBinder::transact refuses user transactions on a binder that is not at
// least system/vintf stability) and answers the NCI handshake libnfc-nci runs
// when NFC turns on:
//
//   open()            -> sendEvent(OPEN_CPLT, OK)
//   write(CORE_RESET) -> CORE_RESET_RSP 40 00 01 00   (NCI 2.0: len 1)
//                        CORE_RESET_NTF 60 00 04 02 00 20 00
//                        (payload[0] = trigger 0x02 CORE_RESET_CMD received,
//                         payload[2] = NCI version 0x20, what
//                         nfc_ncif_proc_reset_rsp() reads after skipping 1)
//   write(CORE_INIT)  -> CORE_INIT_RSP 40 01 14 <20 bytes> (layout parsed by
//                        nfc_enabled(): status, NCI features, max conn, max
//                        CE table, max control payload, 2 HCI bytes, max NFC-V
//                        size, number of RF interfaces, interface entries)
//   coreInitialized() -> sendEvent(POST_INIT_CPLT, OK)
//   every other NCI command (CORE_SET_CONFIG, RF_DISCOVER_MAP,
//   RF_SET_LISTEN_MODE_ROUTING, RF_DISCOVER, RF_DEACTIVATE,
//   CORE_SET_POWER_SUB_STATE, ...) -> RSP with status OK only
//   NFCEE_DISCOVER    -> RSP [00 00] (status OK, 0 NFCEEs)
//   RF_GET_ROUTING / NFCEE_MODE_SET -> RSP [01] FAILED: the NCI 2.0 OK path
//                        of those commands waits for a notification the mock
//                        never sends
//
// No RF_DISCOVER_NTF is ever sent (there are no tags/peers); the stack keeps
// (or re-arms) discovery on its own timer, NFC state is already ON by then.
//
// Wire format: the mock speaks the AIDL NDK transaction layout directly, so
// no AIDL compiler / generated headers are needed at build time (only the
// NDK's libbinder_ndk):
//   - request: the interface header is checked and consumed by libbinder
//     (ABBinder::onTransact -> Parcel::checkInterface), the arguments follow
//     as AParcel data;
//   - reply: AParcel_writeStatusHeader(ok) then return value / out args
//     (AParcel_writeInt32 / AParcel_writeBool / structured parcelable);
//   - transaction codes are FIRST_CALL_TRANSACTION(1) + AIDL method id, and
//     method ids are assigned in declaration order starting at 0
//     (system/tools/aidl aidl.cpp CheckAndAssignMethodIDs).
// Callbacks into libnfc-nci use AIBinder_prepareTransaction on the
// INfcClientCallback binder that open() hands over.
//
// Build (arm64, NDK r27c; no AIDL compiler, no device libs, no HIDL):
//   aarch64-linux-android34-clang++ -std=c++17 -O2 -fPIE -pie \
//       -o nfc-mock.bin nfc_mock.cpp -lbinder_ndk -llog
//
// Runtime: installed as /vendor/bin/hw/android.hardware.nfc-service.mock
// (Magisk module overlay) and started by zelodroid-nfc.rc (service
// zelodroid-nfc-hal, class hal), or by hand from a root shell after boot.
// It registers before com.android.nfc starts its enable task: libnfc-nci
// aborts the NFC process when the HAL is missing. Logs under tag "nfc-mock".
// Needs the VINTF device manifest fragment zelodroid-nfc.xml:
//   <hal format="aidl"><name>android.hardware.nfc</name>
//   <fqname>INfc/default</fqname></hal>
// otherwise servicemanager refuses the VINTF-stable registration
// ("VINTF declaration error") and the framework cannot transact with it.

#include <android/binder_ibinder.h>
#include <android/binder_parcel.h>
#include <android/binder_status.h>
#include <android/log.h>
#include <dlfcn.h>

// The manager/process helpers and the stability marker are exported by the
// device's platform libbinder_ndk.so but are not in the public NDK stubs
// (binder_manager.h / binder_process.h / binder_stability.h are not shipped
// and the stub does not export the symbols), so resolve them with dlsym.

#include <cstdint>
#include <mutex>
#include <vector>

#define LOG_TAG "nfc-mock"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

template <typename T>
T resolveNdkSymbol(const char* name) {
    void* sym = dlsym(RTLD_DEFAULT, name);
    if (sym == nullptr) LOGE("missing libbinder_ndk symbol %s", name);
    return reinterpret_cast<T>(sym);
}

constexpr const char* kNfcDescriptor = "android.hardware.nfc.INfc";
constexpr const char* kCallbackDescriptor = "android.hardware.nfc.INfcClientCallback";
constexpr const char* kServiceName = "android.hardware.nfc.INfc/default";

// android.hardware.nfc.INfc - FIRST_CALL_TRANSACTION(1) + method id.
enum : transaction_code_t {
    kTxOpen = 1,                    // void open(in INfcClientCallback)
    kTxClose = 2,                   // void close(in NfcCloseType)
    kTxCoreInitialized = 3,         // void coreInitialized()
    kTxFactoryReset = 4,            // void factoryReset()
    kTxGetConfig = 5,               // NfcConfig getConfig()
    kTxPowerCycle = 6,              // void powerCycle()
    kTxPreDiscover = 7,             // void preDiscover()
    kTxWrite = 8,                   // int write(in byte[])
    kTxSetEnableVerboseLogging = 9, // void setEnableVerboseLogging(in boolean)
    kTxIsVerboseLoggingEnabled = 10,// boolean isVerboseLoggingEnabled()
    kTxGetInterfaceVersion = 0x00ffffff, // AIDL meta method (id 0xfffffe)
};

// android.hardware.nfc.INfcClientCallback - declared sendData then sendEvent.
enum : transaction_code_t {
    kCbSendData = 1,   // void sendData(in byte[])
    kCbSendEvent = 2,  // void sendEvent(in NfcEvent, in NfcStatus)
};

// android.hardware.nfc.NfcCloseType (int-backed)
enum : int32_t { kCloseDisable = 0, kCloseHostSwitchedOff = 1 };

// android.hardware.nfc.NfcEvent (int-backed)
enum : int32_t {
    kEventOpenCplt = 0,
    kEventCloseCplt = 1,
    kEventPostInitCplt = 2,
    kEventPreDiscoverCplt = 3,
};

// android.hardware.nfc.NfcStatus (int-backed)
enum : int32_t { kNfcStatusOk = 0, kNfcStatusFailed = 1 };

constexpr uint8_t kNciMtData = 0x00;
constexpr uint8_t kNciMtCommand = 0x20;
constexpr uint8_t kNciMtResponse = 0x40;
constexpr uint8_t kNciMtNotification = 0x60;

// HCP (HCI) admin-gate dialogue on the static HCI connection (cid 1). Android
// 14 libnfc-nci only finishes NFA enable once the HCI subsystem completes its
// admin-gate startup (open pipe, session id, whitelist, host list).
constexpr uint8_t kNfaHciCommandType = 0x00;
constexpr uint8_t kNfaHciResponseType = 0x02;
constexpr uint8_t kHciAdminPipe = 0x01;
constexpr uint8_t kHciAnySetParameter = 0x01;
constexpr uint8_t kHciAnyGetParameter = 0x02;
constexpr uint8_t kHciAnyOpenPipe = 0x03;
constexpr uint8_t kHciAdminClearAllPipe = 0x14;
constexpr uint8_t kHciSessionIdentityIndex = 0x01;
constexpr uint8_t kHciHostListIndex = 0x04;
constexpr uint8_t kHciStatusOk = 0x00;

// NCI 2.0 CORE_INIT_RSP payload as parsed by nfc_enabled() in nfc_main.cc:
//   [0]      status = 0x00
//   [1..4]   NCI features (LE) = NCI_FEAT_HCI_NETWORK (0x08): HCI network + SCBR off
//   [5]      max connections = 4
//   [6..7]   max CE (listen-mode routing) table size (LE) = 255 (must be
//            > NFA_EE_MAX_PROTO_TECH_EXT_ROUTE_LEN=60: nfa_ee_api_register
//            computes max_aid_cfg_len = size-60, and 32 made it -28 -> memset crash)
//   [8]      max control packet payload length = 0xFF
//   [9..10]  HCI buffer size 0xFF / credits 4 (must be nonzero: NFC_SetStaticHciCback
//            fires NFC_CONN_CREATE_CEVT only when both are set)
//   [11..12] max NFC-V packet size (LE) = 255
//   [13]     number of supported RF interfaces = 3
//   [14..]   {type, num extensions, extensions[]} per interface:
//            0x01 FRAME, 0x02 ISO_DEP, 0x03 NFC_DEP
const uint8_t kCoreInitRsp[] = {
    0x00,
    0x08, 0x00, 0x00, 0x00,
    0x04,
    0xFF, 0x00,
    0xFF,
    0xFF, 0x04,
    0xFF, 0x00,
    0x03,
    0x01, 0x00,
    0x02, 0x00,
    0x03, 0x00,
};
static_assert(sizeof(kCoreInitRsp) == 20, "CORE_INIT_RSP payload size");

// NCI 2.0 CORE_RESET_RSP payload: status only (len 1 tells the stack to wait
// for the NTF; NCI_CORE_RESET_RSP_LEN(NCI_VERSION_2_0) == 1).
const uint8_t kCoreResetRsp[] = {0x00};
// NCI 2.0 CORE_RESET_NTF payload: [0] trigger = 0x02 (CORE_RESET_CMD
// received), [1] skipped by the stack, [2] NCI version = 0x20 (NCI 2.0),
// [3] config status.
const uint8_t kCoreResetNtf[] = {0x02, 0x00, 0x20, 0x00};

struct MockState {
    std::mutex lock;
    AIBinder* callback = nullptr;  // owned strong ref on INfcClientCallback
    bool verbose = false;
};

MockState g;
AIBinder_Class* gCallbackClass = nullptr;

AIBinder* refCallback() {
    std::lock_guard<std::mutex> lock(g.lock);
    if (g.callback != nullptr) AIBinder_incStrong(g.callback);
    return g.callback;
}

bool hasCallback() {
    std::lock_guard<std::mutex> lock(g.lock);
    return g.callback != nullptr;
}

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

// --- callback (INfcClientCallback) calls ------------------------------------

void transactCallback(AIBinder* cb, transaction_code_t code, AParcel** in) {
    AParcel* out = nullptr;
    binder_status_t ret = AIBinder_transact(cb, code, in, &out, 0);
    if (out != nullptr) AParcel_delete(out);
    if (ret != STATUS_OK) LOGW("callback transact code=%u failed: %d", code, ret);
}

void sendEvent(int32_t event, int32_t status) {
    AIBinder* cb = refCallback();
    if (cb == nullptr) return;
    LOGI("sendEvent evt=%d status=%d", event, status);
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) != STATUS_OK) {
        LOGW("sendEvent: prepareTransaction failed");
        AIBinder_decStrong(cb);
        return;
    }
    AParcel_writeInt32(in, event);
    AParcel_writeInt32(in, status);
    transactCallback(cb, kCbSendEvent, &in);
    AIBinder_decStrong(cb);
}

void sendData(const std::vector<uint8_t>& data) {
    AIBinder* cb = refCallback();
    if (cb == nullptr) return;
    AParcel* in = nullptr;
    if (AIBinder_prepareTransaction(cb, &in) != STATUS_OK) {
        LOGW("sendData: prepareTransaction failed");
        AIBinder_decStrong(cb);
        return;
    }
    static const int8_t kDummy = 0;
    const int8_t* bytes = data.empty() ? &kDummy : reinterpret_cast<const int8_t*>(data.data());
    AParcel_writeByteArray(in, bytes, static_cast<int32_t>(data.size()));
    transactCallback(cb, kCbSendData, &in);
    AIBinder_decStrong(cb);
}

// --- NCI responder ----------------------------------------------------------

void sendNci(uint8_t mt, uint8_t gid, uint8_t oid, const uint8_t* payload, size_t len) {
    std::vector<uint8_t> packet;
    packet.reserve(3 + len);
    packet.push_back(static_cast<uint8_t>(mt | (gid & 0x0F)));
    packet.push_back(static_cast<uint8_t>(oid & 0x3F));
    packet.push_back(static_cast<uint8_t>(len & 0xFF));
    packet.insert(packet.end(), payload, payload + len);
    sendData(packet);
}

void sendRsp(uint8_t gid, uint8_t oid, const uint8_t* payload, size_t len) {
    sendNci(kNciMtResponse, gid, oid, payload, len);
}

void sendRspStatus(uint8_t gid, uint8_t oid, uint8_t status) {
    sendRsp(gid, oid, &status, 1);
}

// Answers one NCI command received through INfc::write(). Only the NCI
// handshake libnfc-nci needs to bring NFC ON is modelled; see the header.
void sendHciResponse(uint8_t cid, uint8_t pipe, uint8_t return_code, const uint8_t* data,
                     size_t len) {
    std::vector<uint8_t> frame;
    frame.reserve(2 + len);
    frame.push_back(static_cast<uint8_t>(0x80 | (pipe & 0x7F)));  // no fragmentation
    frame.push_back(static_cast<uint8_t>((kNfaHciResponseType << 6) | (return_code & 0x3F)));
    if (len > 0) frame.insert(frame.end(), data, data + len);
    std::vector<uint8_t> packet;
    packet.reserve(3 + frame.size());
    packet.push_back(static_cast<uint8_t>(cid & 0x0F));  // PBF=0, CID
    packet.push_back(0x00);
    packet.push_back(static_cast<uint8_t>(frame.size()));
    packet.insert(packet.end(), frame.begin(), frame.end());
    sendData(packet);
}

void handleHciData(const std::vector<uint8_t>& packet) {
    if (packet.size() < 5) return;
    const uint8_t cid = packet[0] & 0x0F;
    const uint8_t pipe = packet[3] & 0x7F;
    const uint8_t type = (packet[4] >> 6) & 0x03;
    const uint8_t inst = packet[4] & 0x3F;
    const uint8_t* payload = packet.data() + 5;
    const size_t payload_len = packet.size() - 5;
    LOGI("HCI rx cid=%u pipe=0x%02x type=%u inst=0x%02x len=%zu p0=%02x p1=%02x", static_cast<unsigned>(cid),
         static_cast<unsigned>(pipe), static_cast<unsigned>(type), static_cast<unsigned>(inst),
         payload_len, payload_len > 0 ? payload[0] : 0, payload_len > 1 ? payload[1] : 0);
    if (cid != 0x01 || type != kNfaHciCommandType || pipe != kHciAdminPipe) {
        sendHciResponse(cid, pipe, kHciStatusOk, nullptr, 0);
        return;
    }
    if (inst == kHciAnyGetParameter && payload_len >= 1) {
        const uint8_t index = payload[0];
        if (index == kHciHostListIndex) {
            // Empty host list: nfa_hci_startup_complete(OK) -> NFA enable done.
            sendHciResponse(cid, pipe, kHciStatusOk, nullptr, 0);
        } else if (index == kHciSessionIdentityIndex) {
            // A session id that cannot match the NV copy makes the stack run
            // ADM_CLEAR_ALL_PIPE and re-set the session id (admin gate flow).
            static const uint8_t kSessionId[8] = {0x5A, 0x5A, 0x5A, 0x5A,
                                                  0x5A, 0x5A, 0x5A, 0x5A};
            sendHciResponse(cid, pipe, kHciStatusOk, kSessionId, sizeof(kSessionId));
        } else {
            sendHciResponse(cid, pipe, kHciStatusOk, nullptr, 0);
        }
        return;
    }
    sendHciResponse(cid, pipe, kHciStatusOk, nullptr, 0);
}

void onNciCommand(const std::vector<uint8_t>& cmd) {
    if (cmd.size() < 3) return;
    const uint8_t mt = cmd[0] & 0xE0;
    const uint8_t gid = cmd[0] & 0x0F;
    const uint8_t oid = cmd[1] & 0x3F;
    if (mt == kNciMtData) {
        handleHciData(cmd);
        return;
    }
    if (mt != kNciMtCommand) return;  // only commands; data/others are ignored
    LOGI("NCI rx gid=%u oid=%u len=%zu", static_cast<unsigned>(gid), static_cast<unsigned>(oid), cmd.size());

    if (gid == 0x00 && oid == 0x00) {  // CORE_RESET_CMD
        LOGI("NCI CORE_RESET_CMD");
        sendRsp(0x00, 0x00, kCoreResetRsp, sizeof(kCoreResetRsp));
        // NTF after the RSP: the stack starts a 2 s timer on the RSP.
        sendNci(kNciMtNotification, 0x00, 0x00, kCoreResetNtf, sizeof(kCoreResetNtf));
    } else if (gid == 0x00 && oid == 0x01) {  // CORE_INIT_CMD
        LOGI("NCI CORE_INIT_CMD");
        sendRsp(0x00, 0x01, kCoreInitRsp, sizeof(kCoreInitRsp));
    } else if (gid == 0x00 && oid == 0x03) {  // CORE_GET_CONFIG_CMD
        // status OK + 3 zero bytes: nfc_ncif_proc_get_config_rsp() reports
        // tlv_size = payload length (one more byte than the TLVs actually
        // present), so leave payload tail bytes to copy from.
        static const uint8_t kGetConfigRsp[] = {0x00, 0x00, 0x00, 0x00};
        sendRsp(0x00, 0x03, kGetConfigRsp, sizeof(kGetConfigRsp));
    } else if (gid == 0x01 && oid == 0x02) {  // RF_GET_LISTEN_MODE_ROUTING_CMD
        // FAILED: with status OK the stack waits for RF_GET_ROUTING_NTF
        // pages and a zero-entry page never completes the event.
        sendRspStatus(0x01, 0x02, 0x01);
    } else if (gid == 0x02 && oid == 0x00) {  // NFCEE_DISCOVER_CMD
        LOGI("NCI NFCEE_DISCOVER_CMD");
        static const uint8_t kDiscoverRsp[] = {0x00, 0x00};  // OK, 0 NFCEEs
        sendRsp(0x02, 0x00, kDiscoverRsp, sizeof(kDiscoverRsp));
    } else if (gid == 0x02 && oid == 0x01) {  // NFCEE_MODE_SET_CMD
        // NCI 2.0 status OK would make the stack wait for NFCEE_MODE_SET_NTF;
        // no NFCEE exists (0 discovered), so this is never needed.
        sendRspStatus(0x02, 0x01, 0x01);
    } else {
        // CORE_SET_CONFIG, RF_DISCOVER_MAP, RF_SET_LISTEN_MODE_ROUTING,
        // RF_DISCOVER, RF_DEACTIVATE, CORE_SET_POWER_SUB_STATE, ...: the
        // stack only reads the status byte.
        LOGI("NCI cmd gid=%u oid=%u -> RSP OK", static_cast<unsigned>(gid),
             static_cast<unsigned>(oid));
        sendRspStatus(gid, oid, 0x00);
    }
}

// --- getConfig() payload -------------------------------------------------------

// android.hardware.nfc.NfcConfig is a structured AIDL parcelable: int32 total
// size (including itself), then the fields in AIDL order. On the wire every
// bool/byte/enum field is a 4-byte int32 (Parcel::writeByte/writeBool call
// writeInt32) and every byte[] is int32 length + padded bytes.
//   bool nfaPollBailOutMode
//   PresenceCheckAlgorithm presenceCheckAlgorithm (byte-backed enum)
//   ProtocolDiscoveryConfig nfaProprietaryCfg: int32 size + 9 byte fields
//   7 bytes: defaultOffHostRoute, defaultOffHostRouteFelica,
//            defaultSystemCodeRoute, defaultSystemCodePowerState,
//            defaultRoute, offHostESEPipeId, offHostSIMPipeId
//   int maxIsoDepTransceiveLength
//   byte[] hostAllowlist, offHostRouteUicc, offHostRouteEse
//   byte defaultIsoDepRoute
void writeNfcConfig(AParcel* out) {
    static const int8_t kEmpty = 0;
    // 4 size + 4 bool + 4 presence + (4 + 9*4) nested + 7*4 bytes + 4 int +
    // 4*3 empty arrays + 4 defaultIsoDepRoute = 100.
    constexpr int32_t kConfigSize = 100;
    constexpr int32_t kProprietarySize = 4 + 9 * 4;  // 40
    AParcel_writeInt32(out, kConfigSize);
    AParcel_writeBool(out, false);                    // nfaPollBailOutMode
    AParcel_writeByte(out, 0);                        // presenceCheckAlgorithm DEFAULT
    AParcel_writeInt32(out, kProprietarySize);        // nfaProprietaryCfg
    for (int i = 0; i < 9; ++i) AParcel_writeByte(out, 0);
    for (int i = 0; i < 7; ++i) AParcel_writeByte(out, 0);
    AParcel_writeInt32(out, 261);                     // maxIsoDepTransceiveLength
    AParcel_writeByteArray(out, &kEmpty, 0);          // hostAllowlist
    AParcel_writeByteArray(out, &kEmpty, 0);          // offHostRouteUicc
    AParcel_writeByteArray(out, &kEmpty, 0);          // offHostRouteEse
    AParcel_writeByte(out, 0);                        // defaultIsoDepRoute
}

bool byteArrayAllocator(void* data, int32_t length, int8_t** outBuffer) {
    auto* vec = static_cast<std::vector<uint8_t>*>(data);
    if (length < 0) {  // null array on the wire
        *outBuffer = nullptr;
        return true;
    }
    vec->resize(static_cast<size_t>(length));
    *outBuffer = vec->empty() ? nullptr : reinterpret_cast<int8_t*>(vec->data());
    return true;
}

// --- INfc service --------------------------------------------------------------

void* nfcOnCreate(void* /*args*/) { return nullptr; }
void nfcOnDestroy(void* /*userdata*/) {}

binder_status_t nfcOnTransact(AIBinder* /*binder*/, transaction_code_t code, const AParcel* in,
                              AParcel* out) {
    switch (code) {
        case kTxOpen: {
            AIBinder* cb = nullptr;
            if (AParcel_readStrongBinder(in, &cb) != STATUS_OK) {
                return replyServiceError(out, kNfcStatusFailed);
            }
            // The callback binder is a remote proxy in this process: it needs
            // its class (descriptor android.hardware.nfc.INfcClientCallback,
            // the header AIBinder_prepareTransaction writes) before it can be
            // called back. associateClass round-trips the descriptor once.
            if (cb != nullptr && !AIBinder_associateClass(cb, gCallbackClass)) {
                LOGW("open: callback class association failed");
            }
            {
                std::lock_guard<std::mutex> lock(g.lock);
                if (g.callback != nullptr) AIBinder_decStrong(g.callback);
                g.callback = cb;  // takes over the strong ref from the parcel
            }
            LOGI("open: callback=%p", static_cast<void*>(cb));
            replyOk(out);
            // The controller is instantly ready: report OPEN_CPLT, the stack
            // then sends CORE_RESET_CMD through write().
            if (cb != nullptr) sendEvent(kEventOpenCplt, kNfcStatusOk);
            return STATUS_OK;
        }
        case kTxClose: {
            int32_t type = kCloseDisable;
            if (AParcel_readInt32(in, &type) != STATUS_OK || !hasCallback()) {
                return replyServiceError(out, kNfcStatusFailed);
            }
            LOGI("close type=%d", type);
            replyOk(out);
            sendEvent(kEventCloseCplt, kNfcStatusOk);
            {
                std::lock_guard<std::mutex> lock(g.lock);
                if (g.callback != nullptr) {
                    AIBinder_decStrong(g.callback);
                    g.callback = nullptr;
                }
            }
            return STATUS_OK;
        }
        case kTxCoreInitialized: {
            if (!hasCallback()) return replyServiceError(out, kNfcStatusFailed);
            LOGI("coreInitialized");
            replyOk(out);
            sendEvent(kEventPostInitCplt, kNfcStatusOk);
            return STATUS_OK;
        }
        case kTxFactoryReset: {
            LOGI("factoryReset");
            return replyOk(out);
        }
        case kTxGetConfig: {
            LOGI("getConfig");
            replyOk(out);
            writeNfcConfig(out);
            return STATUS_OK;
        }
        case kTxPowerCycle: {
            if (!hasCallback()) return replyServiceError(out, kNfcStatusFailed);
            LOGI("powerCycle");
            replyOk(out);
            sendEvent(kEventOpenCplt, kNfcStatusOk);
            return STATUS_OK;
        }
        case kTxPreDiscover: {
            // No vendor pre-discover: an error status makes
            // NfcAdaptation::HalPrediscover() return false and the stack sends
            // the pending RF_DISCOVER immediately (no PRE_DISCOVER_CPLT wait).
            return replyServiceError(out, kNfcStatusFailed);
        }
        case kTxWrite: {
            std::vector<uint8_t> data;
            if (AParcel_readByteArray(in, &data, byteArrayAllocator) != STATUS_OK) {
                return replyServiceError(out, kNfcStatusFailed);
            }
            replyOk(out);
            AParcel_writeInt32(out, static_cast<int32_t>(data.size()));
            onNciCommand(data);
            return STATUS_OK;
        }
        case kTxSetEnableVerboseLogging: {
            bool enable = false;
            if (AParcel_readBool(in, &enable) != STATUS_OK) {
                return replyServiceError(out, kNfcStatusFailed);
            }
            {
                std::lock_guard<std::mutex> lock(g.lock);
                g.verbose = enable;
            }
            return replyOk(out);
        }
        case kTxIsVerboseLoggingEnabled: {
            bool verbose;
            {
                std::lock_guard<std::mutex> lock(g.lock);
                verbose = g.verbose;
            }
            replyOk(out);
            AParcel_writeBool(out, verbose);
            return STATUS_OK;
        }
        case kTxGetInterfaceVersion: {
            static constexpr int32_t kVersion = 1;
            replyOk(out);
            AParcel_writeInt32(out, kVersion);
            return STATUS_OK;
        }
        default:
            LOGW("unknown transaction %u", code);
            return STATUS_UNKNOWN_TRANSACTION;
    }
}

void* callbackOnCreate(void* args) { return args; }
void callbackOnDestroy(void* /*userdata*/) {}
binder_status_t callbackOnTransact(AIBinder* /*binder*/, transaction_code_t code,
                                   const AParcel* /*in*/, AParcel* /*out*/) {
    LOGW("unexpected callback transaction %u", code);
    return STATUS_UNKNOWN_TRANSACTION;
}

}  // namespace

int main() {
    LOGI("nfc-mock starting (AIDL %s)", kServiceName);

    gCallbackClass = AIBinder_Class_define(kCallbackDescriptor, callbackOnCreate,
                                           callbackOnDestroy, callbackOnTransact);
    AIBinder_Class* nfcClass = AIBinder_Class_define(kNfcDescriptor, nfcOnCreate, nfcOnDestroy,
                                                     nfcOnTransact);
    if (gCallbackClass == nullptr || nfcClass == nullptr) {
        LOGE("AIBinder_Class_define failed");
        return 1;
    }

    auto setMaxThreads = resolveNdkSymbol<void (*)(uint32_t)>("ABinderProcess_setThreadPoolMaxThreadCount");
    auto startPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_startThreadPool");
    auto joinPool = resolveNdkSymbol<void (*)(void)>("ABinderProcess_joinThreadPool");
    auto addService = resolveNdkSymbol<binder_exception_t (*)(AIBinder*, const char*)>("AServiceManager_addService");
    auto markVintf = resolveNdkSymbol<void (*)(AIBinder*)>("AIBinder_markVintfStability");
    if (setMaxThreads == nullptr || startPool == nullptr || joinPool == nullptr || addService == nullptr) {
        LOGE("libbinder_ndk does not export the platform manager/process helpers");
        return 1;
    }
    setMaxThreads(4);
    startPool();

    AIBinder* nfc = AIBinder_new(nfcClass, nullptr);
    if (nfc == nullptr) {
        LOGE("AIBinder_new failed");
        return 1;
    }
    // The framework client (platform process) may only transact with a
    // VINTF-stable binder, and servicemanager only accepts a VINTF-stable
    // registration when the name is declared in the device VINTF manifest
    // (zelodroid-nfc.xml fragment).
    if (markVintf != nullptr) {
        markVintf(nfc);
    } else {
        LOGW("AIBinder_markVintfStability missing; the framework cannot call the mock");
    }

    binder_exception_t ex = addService(nfc, kServiceName);
    if (ex != STATUS_OK) {
        LOGE("AServiceManager_addService(%s) failed: %d", kServiceName, ex);
        return 1;
    }
    LOGI("registered android.hardware.nfc.INfc/default (%p)", static_cast<void*>(nfc));
    joinPool();
    return 0;
}
