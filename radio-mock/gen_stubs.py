import re

implemented = {
    'setResponseFunctions', 'getIccCardStatus', 'getImsiForApp', 'getCurrentCalls',
    'getSignalStrength', 'getVoiceRegistrationState', 'getDataRegistrationState',
    'getOperator', 'getDeviceIdentity', 'getBasebandVersion', 'setRadioPower',
    'getNetworkSelectionMode', 'getPreferredNetworkType', 'getDataCallList',
    'getRadioCapability',
    'setCarrierInfoForImsiEncryption', 'setSimCardPower_1_1', 'startNetworkScan',
    'stopNetworkScan', 'startKeepalive', 'stopKeepalive',
    'startNetworkScan_1_2', 'setIndicationFilter_1_2', 'setSignalStrengthReportingCriteria',
    'setLinkCapacityReportingCriteria', 'setupDataCall_1_2', 'deactivateDataCall_1_2',
}
stubs = []
seen = set()
for version in ('1.0', '1.1', '1.2'):
    src = open('out/android/hardware/radio/%s/IRadio.h' % version).read()
    for m in re.finditer(r'virtual ::android::hardware::Return<void> (\w+)\(([^;]*?)\) = 0;', src, re.S):
        name = m.group(1)
        if name in implemented or name in seen:
            continue
        seen.add(name)
        params = ' '.join(m.group(2).split())
        stubs.append('    ::android::hardware::Return<void> %s(%s) override { return ::android::hardware::Void(); }' % (name, params))
open('radio-mock/stubs.inc', 'w').write('\n'.join(stubs) + '\n')
print('stubs:', len(stubs))
