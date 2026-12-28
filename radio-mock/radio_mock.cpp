// radio_mock.cpp - android.hardware.radio@1.2 HIDL mock for the ZeloDroid
// Android 14 stack: brings telephony up with one USIM, HOME registration and
// stable identity values so Settings shows IMEI, SIM status, operator and
// signal bars. The identity values come from the environment that the boot
// service fills from the device's identity files.
//
// Registered as V1_2::IRadio (the manifest declares 1.0/1.1/1.2): the
// Android 14 framework needs the 1.2 CardStatus (slotPortMapping) - the 1.0
// response leaves mSlotPortMapping null and UiccController crashes.
#include <android/hardware/radio/1.2/IRadio.h>
#include <android/hardware/radio/1.2/IRadioIndication.h>
#include <android/hardware/radio/1.2/IRadioResponse.h>
#include <android/hardware/radio/1.2/types.h>
#include <android-base/logging.h>
#include <hidl/HidlTransportSupport.h>
#include <hidl/LegacySupport.h>

#include <cstdlib>
#include <string>

using namespace android::hardware::radio::V1_0;
namespace V1_0 = android::hardware::radio::V1_0;
namespace V1_1 = android::hardware::radio::V1_1;
namespace V1_2 = android::hardware::radio::V1_2;
using android::hardware::hidl_string;
using android::hardware::hidl_vec;
using android::hardware::Return;
using android::hardware::Void;
using android::sp;

namespace {

std::string envOr(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && *value != '\0') ? std::string(value) : std::string(fallback);
}

class RadioMock : public V1_2::IRadio {
  public:
    sp<V1_0::IRadioResponse> mResponse;
    sp<V1_0::IRadioIndication> mIndication;
    sp<V1_2::IRadioResponse> mResponse12;
    sp<V1_2::IRadioIndication> mIndication12;

    std::string mImei = envOr("ZELO_RADIO_IMEI", "359778720346020");
    std::string mMeid = envOr("ZELO_RADIO_MEID", "E2C9F816C52E35");
    std::string mImsi = envOr("ZELO_RADIO_IMSI", "310260977435636");
    std::string mMcc = envOr("ZELO_RADIO_MCC", "310");
    std::string mMnc = envOr("ZELO_RADIO_MNC", "260");
    std::string mAlphaLong = envOr("ZELO_RADIO_OPERATOR", "T-Mobile");
    std::string mAlphaShort = envOr("ZELO_RADIO_OPERATOR_SHORT", "T-Mobile");
    std::string mIccid = "8901260" + mImsi.substr(6) + "1";

    static RadioResponseInfo ok(int32_t serial) {
        RadioResponseInfo info;
        info.type = RadioResponseType::SOLICITED;
        info.serial = serial;
        info.error = RadioError::NONE;
        return info;
    }

    static RadioResponseInfo fail(int32_t serial, RadioError error) {
        RadioResponseInfo info;
        info.type = RadioResponseType::SOLICITED;
        info.serial = serial;
        info.error = error;
        return info;
    }

    void fillCellIdentity(CellIdentity& identity) {
        identity.cellInfoType = CellInfoType::LTE;
        CellIdentityLte lte;
        lte.mcc = mMcc;
        lte.mnc = mMnc;
        lte.ci = 1234567;
        lte.pci = 100;
        lte.tac = 1234;
        lte.earfcn = 6300;
        identity.cellIdentityLte.resize(1);
        identity.cellIdentityLte[0] = lte;
    }

    Return<void> setResponseFunctions(const sp<V1_0::IRadioResponse>& radioResponse,
                                      const sp<V1_0::IRadioIndication>& radioIndication) override {
        mResponse = radioResponse;
        mIndication = radioIndication;
        mResponse12 = nullptr;
        mIndication12 = nullptr;
        if (radioResponse != nullptr) {
            sp<V1_1::IRadioResponse> v11 = V1_1::IRadioResponse::castFrom(radioResponse);
            if (v11 != nullptr) mResponse12 = V1_2::IRadioResponse::castFrom(v11);
        }
        if (radioIndication != nullptr) {
            sp<V1_1::IRadioIndication> v11 = V1_1::IRadioIndication::castFrom(radioIndication);
            if (v11 != nullptr) mIndication12 = V1_2::IRadioIndication::castFrom(v11);
        }
        LOG(INFO) << "radio-mock: setResponseFunctions v12=" << (mResponse12 != nullptr);
        if (mIndication != nullptr) {
            mIndication->radioStateChanged(RadioIndicationType::UNSOLICITED, RadioState::ON);
        }
        return Void();
    }

    Return<void> getIccCardStatus(int32_t serial) override {
        if (mResponse == nullptr) return Void();
        CardStatus status;
        status.cardState = CardState::PRESENT;
        status.universalPinState = PinState::DISABLED;
        status.gsmUmtsSubscriptionAppIndex = 0;
        status.cdmaSubscriptionAppIndex = -1;
        status.imsSubscriptionAppIndex = -1;
        status.applications.resize(1);
        AppStatus& app = status.applications[0];
        app.appType = AppType::USIM;
        app.appState = AppState::READY;
        app.persoSubstate = PersoSubstate::READY;
        app.aidPtr = "A0000000871002FF494D53";
        app.appLabelPtr = "USIM";
        app.pin1Replaced = 0;
        app.pin1 = PinState::DISABLED;
        app.pin2 = PinState::DISABLED;
        if (mResponse12 != nullptr) {
            V1_2::CardStatus status12;
            status12.base = status;
            status12.physicalSlotId = 0;
            status12.atr = "";
            status12.iccid = mIccid;
            mResponse12->getIccCardStatusResponse_1_2(ok(serial), status12);
        } else {
            mResponse->getIccCardStatusResponse(ok(serial), status);
        }
        return Void();
    }

    Return<void> getImsiForApp(int32_t serial, const hidl_string&) override {
        if (mResponse != nullptr) mResponse->getIMSIForAppResponse(ok(serial), mImsi);
        return Void();
    }

    Return<void> getCurrentCalls(int32_t serial) override {
        if (mResponse != nullptr) mResponse->getCurrentCallsResponse(ok(serial), hidl_vec<Call>());
        return Void();
    }

    Return<void> getSignalStrength(int32_t serial) override {
        if (mResponse == nullptr) return Void();
        SignalStrength ss{};
        ss.gw.signalStrength = 25;
        ss.gw.bitErrorRate = 99;
        ss.lte.signalStrength = 34;
        ss.lte.rsrp = 50;
        ss.lte.rsrq = 20;
        ss.lte.rssnr = 24;
        ss.lte.cqi = 15;
        mResponse->getSignalStrengthResponse(ok(serial), ss);
        return Void();
    }

    Return<void> getVoiceRegistrationState(int32_t serial) override {
        if (mResponse == nullptr) return Void();
        VoiceRegStateResult result;
        result.regState = RegState::REG_HOME;
        result.rat = static_cast<int32_t>(RadioTechnology::LTE);
        result.cssSupported = false;
        result.roamingIndicator = 0;
        result.systemIsInPrl = 0;
        result.defaultRoamingIndicator = 0;
        result.reasonForDenial = 0;
        fillCellIdentity(result.cellIdentity);
        mResponse->getVoiceRegistrationStateResponse(ok(serial), result);
        return Void();
    }

    Return<void> getDataRegistrationState(int32_t serial) override {
        if (mResponse == nullptr) return Void();
        DataRegStateResult result;
        result.regState = RegState::REG_HOME;
        result.rat = static_cast<int32_t>(RadioTechnology::LTE);
        result.reasonDataDenied = 0;
        result.maxDataCalls = 1;
        fillCellIdentity(result.cellIdentity);
        mResponse->getDataRegistrationStateResponse(ok(serial), result);
        return Void();
    }

    Return<void> getOperator(int32_t serial) override {
        if (mResponse != nullptr) {
            mResponse->getOperatorResponse(ok(serial), mAlphaLong, mAlphaShort, mMcc + mMnc);
        }
        return Void();
    }

    Return<void> getDeviceIdentity(int32_t serial) override {
        if (mResponse != nullptr) {
            mResponse->getDeviceIdentityResponse(ok(serial), mImei, mImei, "", mMeid);
        }
        return Void();
    }

    Return<void> getBasebandVersion(int32_t serial) override {
        if (mResponse != nullptr) mResponse->getBasebandVersionResponse(ok(serial), "MPSS.DE.3.1-00001");
        return Void();
    }

    Return<void> setRadioPower(int32_t serial, bool on) override {
        if (mResponse != nullptr) mResponse->setRadioPowerResponse(ok(serial));
        if (mIndication != nullptr) {
            mIndication->radioStateChanged(RadioIndicationType::UNSOLICITED,
                                           on ? RadioState::ON : RadioState::OFF);
        }
        return Void();
    }

    Return<void> getNetworkSelectionMode(int32_t serial) override {
        if (mResponse != nullptr) mResponse->getNetworkSelectionModeResponse(ok(serial), false);
        return Void();
    }

    Return<void> getPreferredNetworkType(int32_t serial) override {
        if (mResponse != nullptr) {
            mResponse->getPreferredNetworkTypeResponse(ok(serial), PreferredNetworkType::LTE_GSM_WCDMA);
        }
        return Void();
    }

    Return<void> getDataCallList(int32_t serial) override {
        if (mResponse != nullptr) {
            mResponse->getDataCallListResponse(ok(serial), hidl_vec<SetupDataCallResult>());
        }
        return Void();
    }

    Return<void> getRadioCapability(int32_t serial) override {
        if (mResponse == nullptr) return Void();
        RadioCapability capability;
        capability.session = 1;
        capability.phase = RadioCapabilityPhase::CONFIGURED;
        capability.raf = static_cast<int32_t>(RadioAccessFamily::LTE) | static_cast<int32_t>(RadioAccessFamily::GSM);
        capability.logicalModemUuid = "modem-uuid-0";
        capability.status = RadioCapabilityStatus::NONE;
        mResponse->getRadioCapabilityResponse(ok(serial), capability);
        return Void();
    }

    // --- radio@1.1 additions ---
    Return<void> setCarrierInfoForImsiEncryption(int32_t serial,
                                                 const V1_1::ImsiEncryptionInfo& /* imsiEncryptionInfo */) override {
        if (mResponse12 != nullptr) mResponse12->setCarrierInfoForImsiEncryptionResponse(ok(serial));
        return Void();
    }

    Return<void> setSimCardPower_1_1(int32_t serial, V1_1::CardPowerState /* powerUp */) override {
        if (mResponse12 != nullptr) mResponse12->setSimCardPowerResponse_1_1(ok(serial));
        return Void();
    }

    Return<void> startNetworkScan(int32_t serial, const V1_1::NetworkScanRequest& /* request */) override {
        if (mResponse12 != nullptr) mResponse12->startNetworkScanResponse(ok(serial));
        return Void();
    }

    Return<void> stopNetworkScan(int32_t serial) override {
        if (mResponse12 != nullptr) mResponse12->stopNetworkScanResponse(ok(serial));
        return Void();
    }

    Return<void> startKeepalive(int32_t serial, const V1_1::KeepaliveRequest& /* keepalive */) override {
        if (mResponse12 != nullptr) {
            V1_1::KeepaliveStatus status;
            status.sessionHandle = 0;
            status.code = V1_1::KeepaliveStatusCode::INACTIVE;
            mResponse12->startKeepaliveResponse(ok(serial), status);
        }
        return Void();
    }

    Return<void> stopKeepalive(int32_t serial, int32_t /* sessionHandle */) override {
        if (mResponse12 != nullptr) mResponse12->stopKeepaliveResponse(ok(serial));
        return Void();
    }

    // --- radio@1.2 additions ---
    Return<void> startNetworkScan_1_2(int32_t serial, const V1_2::NetworkScanRequest& /* request */) override {
        if (mResponse12 != nullptr) mResponse12->startNetworkScanResponse(ok(serial));
        return Void();
    }

    Return<void> setIndicationFilter_1_2(int32_t serial, int32_t /* indicationFilter */) override {
        if (mResponse != nullptr) mResponse->setIndicationFilterResponse(ok(serial));
        return Void();
    }

    Return<void> setSignalStrengthReportingCriteria(int32_t serial, int32_t /* hysteresisMs */,
                                                    int32_t /* hysteresisDb */,
                                                    const hidl_vec<int32_t>& /* thresholdsDbm */,
                                                    V1_2::AccessNetwork /* accessNetwork */) override {
        if (mResponse12 != nullptr) mResponse12->setSignalStrengthReportingCriteriaResponse(ok(serial));
        return Void();
    }

    Return<void> setLinkCapacityReportingCriteria(int32_t serial, int32_t /* hysteresisMs */,
                                                  int32_t /* hysteresisDlKbps */,
                                                  int32_t /* hysteresisUlKbps */,
                                                  const hidl_vec<int32_t>& /* thresholdsDownlinkKbps */,
                                                  const hidl_vec<int32_t>& /* thresholdsUplinkKbps */,
                                                  V1_2::AccessNetwork /* accessNetwork */) override {
        if (mResponse12 != nullptr) mResponse12->setLinkCapacityReportingCriteriaResponse(ok(serial));
        return Void();
    }

    Return<void> setupDataCall_1_2(int32_t serial, V1_2::AccessNetwork /* accessNetwork */,
                                   const DataProfileInfo& /* dataProfileInfo */,
                                   bool /* modemCognitive */, bool /* roamingAllowed */,
                                   bool /* isRoaming */, V1_2::DataRequestReason /* reason */,
                                   const hidl_vec<hidl_string>& /* addresses */,
                                   const hidl_vec<hidl_string>& /* dnses */) override {
        if (mResponse12 != nullptr) {
            SetupDataCallResult result{};
            mResponse12->setupDataCallResponse(fail(serial, RadioError::REQUEST_NOT_SUPPORTED), result);
        }
        return Void();
    }

    Return<void> deactivateDataCall_1_2(int32_t serial, int32_t /* cid */,
                                        V1_2::DataRequestReason /* reason */) override {
        if (mResponse != nullptr) mResponse->deactivateDataCallResponse(ok(serial));
        return Void();
    }

#include "stubs.inc"
};

}  // namespace

int main(int argc, char** argv) {
    android::hardware::configureRpcThreadpool(1, true);
    sp<RadioMock> radio = new RadioMock();
    const char* slot = (argc > 1) ? argv[1] : "slot1";
    android::status_t status = radio->registerAsService(slot);
    if (status != android::OK) {
        LOG(ERROR) << "radio-mock: registerAsService(" << slot << ") failed: " << status;
        return 1;
    }
    LOG(INFO) << "radio-mock: registered android.hardware.radio@1.2::IRadio/" << slot;
    android::hardware::joinRpcThreadpool();
    return 0;
}
