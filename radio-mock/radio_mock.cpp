// radio_mock.cpp - android.hardware.radio@1.0 HIDL mock for the ZeloDroid
// Android 14 stack: brings telephony up with one USIM, HOME registration and
// stable identity values so Settings shows IMEI, SIM status, operator and
// signal bars. The identity values come from the environment that the boot
// service fills from the device's identity files.
#include <android/hardware/radio/1.0/IRadio.h>
#include <android/hardware/radio/1.0/IRadioIndication.h>
#include <android/hardware/radio/1.0/IRadioResponse.h>
#include <android/hardware/radio/1.0/types.h>
#include <android-base/logging.h>
#include <hidl/HidlTransportSupport.h>
#include <hidl/LegacySupport.h>

#include <cstdlib>
#include <string>

using namespace android::hardware::radio::V1_0;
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

class RadioMock : public IRadio {
  public:
    sp<IRadioResponse> mResponse;
    sp<IRadioIndication> mIndication;

    std::string mImei = envOr("ZELO_RADIO_IMEI", "359778720346020");
    std::string mMeid = envOr("ZELO_RADIO_MEID", "E2C9F816C52E35");
    std::string mImsi = envOr("ZELO_RADIO_IMSI", "310260977435636");
    std::string mMcc = envOr("ZELO_RADIO_MCC", "310");
    std::string mMnc = envOr("ZELO_RADIO_MNC", "260");
    std::string mAlphaLong = envOr("ZELO_RADIO_OPERATOR", "T-Mobile");
    std::string mAlphaShort = envOr("ZELO_RADIO_OPERATOR_SHORT", "T-Mobile");

    static RadioResponseInfo ok(int32_t serial) {
        RadioResponseInfo info;
        info.type = RadioResponseType::SOLICITED;
        info.serial = serial;
        info.error = RadioError::NONE;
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

    Return<void> setResponseFunctions(const sp<IRadioResponse>& radioResponse,
                                      const sp<IRadioIndication>& radioIndication) override {
        mResponse = radioResponse;
        mIndication = radioIndication;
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
        mResponse->getIccCardStatusResponse(ok(serial), status);
        return Void();
    }

    Return<void> getImsiForApp(int32_t serial, const hidl_string&) override {
        if (mResponse != nullptr) mResponse->getImsiForAppResponse(ok(serial), mImsi);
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
    LOG(INFO) << "radio-mock: registered android.hardware.radio@1.0::IRadio/" << slot;
    android::hardware::joinRpcThreadpool();
    return 0;
}
