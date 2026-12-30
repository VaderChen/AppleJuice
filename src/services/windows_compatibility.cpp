#include "callback_return_sites.hpp"
#include "process_snapshot_page.hpp"
#include "visible_processors.hpp"
#include "crt_random.hpp"
#include "sqlite_format.hpp"
#include "speech_host.hpp"
#include "sqlite_heap_call.h"
#include "monotonic_clock.hpp"
#include "crt_bounded_length.hpp"
#include "ansi_codepage.hpp"
#include "nls_conversion.hpp"
#include "dialing_codes.hpp"
#include "token_elevation.hpp"
#include "cabinet_archive.hpp"
#include "mspatch_pa19.hpp"
#include "service_callback_task.hpp"
#include "touch_hit_testing.hpp"
#include <map>
#include <numbers>
#include <zlib.h>
#include "mapi_property_tag.h"
#include "mapi_restriction.hpp"
#include "x64arm/network_files.hpp"
#include "mapi_scalar_compare.h"
#include "mapi_hex.h"
#include "mapi_filetime.h"
#include "ole_build_version.h"
#include "windows_path_character.h"
#include "windows_system_info_layout.hpp"
#include "x64arm/windows_services.hpp"
#include "crt_os_error.hpp"
#include "bluetooth_sdp.hpp"
#include "virtual_firmware.hpp"
#include "x3daudio.hpp"
#include "windows_crt_character.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/process_debugger.hpp"
#include "x64arm/unicode.hpp"
#include "windows_processor_features.hpp"
#include "x64arm/windows_version.hpp"
#include "x64arm/windows_power.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_system_paths.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/process_identity.hpp"
#include <set>
#include <deque>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <array>
#include <random>
#include <bit>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace x64arm {
std::span<const WindowsServiceDescriptor> compatibility_service_descriptors() {
#define CM_SERVICE(symbol,count,narrow) {"setupapi.dll",symbol,count,0,0,narrow},{"cfgmgr32.dll",symbol,count,0,0,narrow}
    static constexpr WindowsServiceDescriptor table[]{
        {"applejuice-pcap-host.dll","OpenCaptureFile",5,0,0,4,true},
        {"snmpapi.dll","SnmpUtilMemAlloc",1,0,0,1},{"snmpapi.dll","SnmpUtilMemFree",1,0,0,0},{"snmpapi.dll","SnmpUtilMemReAlloc",2,0,0,2},{"snmpapi.dll","SnmpUtilOidCpy",2,0,0,0},{"snmpapi.dll","SnmpUtilOidFree",1,0,0,0},{"snmpapi.dll","SnmpUtilOidAppend",2,0,0,0},{"snmpapi.dll","SnmpUtilOidCmp",2,0,0,0},{"snmpapi.dll","SnmpUtilOidNCmp",3,0,0,4},{"snmpapi.dll","SnmpUtilOctetsCpy",2,0,0,0},{"snmpapi.dll","SnmpUtilOctetsFree",1,0,0,0},{"snmpapi.dll","SnmpUtilOctetsCmp",2,0,0,0},{"snmpapi.dll","SnmpUtilOctetsNCmp",3,0,0,4},{"snmpapi.dll","SnmpUtilAsnAnyCpy",2,0,0,0},{"snmpapi.dll","SnmpUtilAsnAnyFree",1,0,0,0},{"snmpapi.dll","SnmpUtilVarBindCpy",2,0,0,0},{"snmpapi.dll","SnmpUtilVarBindFree",1,0,0,0},{"snmpapi.dll","SnmpUtilVarBindListCpy",2,0,0,0},{"snmpapi.dll","SnmpUtilVarBindListFree",1,0,0,0},{"snmpapi.dll","SnmpUtilOidToA",1,0,0,0},{"snmpapi.dll","SnmpUtilIdsToA",2,0,0,2},{"snmpapi.dll","SnmpUtilPrintOid",1,0,0,0},{"snmpapi.dll","SnmpUtilPrintAsnAny",1,0,0,0},{"snmpapi.dll","SnmpSvcInitUptime",0,0,0,0},{"snmpapi.dll","SnmpSvcGetUptime",0,0,0,0},
        {"snmpapi.dll","SnmpSvcSetLogLevel",1,0,0,1},{"snmpapi.dll","SnmpSvcSetLogType",1,0,0,1},{"snmpapi.dll","SnmpUtilDbgPrint",2,0,0,1,true},
        {"difxapi.dll","DriverPackagePreinstallA",2,0,0,2},{"difxapi.dll","DriverPackagePreinstallW",2,0,0,2},{"difxapi.dll","DriverPackageInstallA",4,0,0,2},{"difxapi.dll","DriverPackageInstallW",4,0,0,2},{"difxapi.dll","DriverPackageUninstallA",4,0,0,2},{"difxapi.dll","DriverPackageUninstallW",4,0,0,2},{"difxapi.dll","DriverPackageGetPathA",3,0,0,0},{"difxapi.dll","DriverPackageGetPathW",3,0,0,0},{"difxapi.dll","SetDifxLogCallbackA",2,0,0,0},{"difxapi.dll","SetDifxLogCallbackW",2,0,0,0},{"difxapi.dll","DIFXAPISetLogCallbackA",2,0,0,0},{"difxapi.dll","DIFXAPISetLogCallbackW",2,0,0,0},
        {"rstrtmgr.dll","RmStartSession",3,0,0,2},{"rstrtmgr.dll","RmJoinSession",2},{"rstrtmgr.dll","RmEndSession",1,0,0,1},{"rstrtmgr.dll","RmRegisterResources",7,0,0,0x2b},{"rstrtmgr.dll","RmGetList",5,0,0,1},{"rstrtmgr.dll","RmAddFilter",5,0,0,0x11},{"rstrtmgr.dll","RmRemoveFilter",4,0,0,1},{"rstrtmgr.dll","RmShutdown",3,0,0,3},{"rstrtmgr.dll","RmRestart",3,0,0,3},{"rstrtmgr.dll","RmCancelCurrentTask",1,0,0,1},{"rstrtmgr.dll","RmGetFilterList",4,0,0,5},
        {"wsdapi.dll","WSDAllocateLinkedMemory",2},{"wsdapi.dll","WSDAttachLinkedMemory",2},{"wsdapi.dll","WSDDetachLinkedMemory",1},{"wsdapi.dll","WSDFreeLinkedMemory",1},
        {"rasapi32.dll","RasConnectionNotificationA",3,0,0,0x6},{"rasapi32.dll","RasConnectionNotificationW",3,0,0,0x6},{"rasapi32.dll","RasCreatePhonebookEntryA",2,0,0,0x1},{"rasapi32.dll","RasCreatePhonebookEntryW",2,0,0,0x1},
        {"rasapi32.dll","RasDeleteEntryA",2,0,0,0x0},{"rasapi32.dll","RasDeleteEntryW",2,0,0,0x0},{"rasapi32.dll","RasDeleteSubEntryA",3,0,0,0x4},{"rasapi32.dll","RasDeleteSubEntryW",3,0,0,0x4},
        {"rasdlg.dll","RasPhonebookDlgA",3},{"rasdlg.dll","RasPhonebookDlgW",3},{"rasdlg.dll","RasEntryDlgA",3},{"rasdlg.dll","RasEntryDlgW",3},
        {"rasdlg.dll","RasDialDlgA",4},{"rasdlg.dll","RasDialDlgW",4},
        {"rasapi32.dll","RasDialA",6,0,0,0x8},{"rasapi32.dll","RasDialW",6,0,0,0x8},{"rasapi32.dll","RasEditPhonebookEntryA",3,0,0,0x1},{"rasapi32.dll","RasEditPhonebookEntryW",3,0,0,0x1},
        {"rasapi32.dll","RasEnumAutodialAddressesA",3,0,0,0x0},{"rasapi32.dll","RasEnumAutodialAddressesW",3,0,0,0x0},{"rasapi32.dll","RasEnumConnectionsA",3,0,0,0x0},{"rasapi32.dll","RasEnumConnectionsW",3,0,0,0x0},
        {"rasapi32.dll","RasEnumDevicesA",3,0,0,0x0},{"rasapi32.dll","RasEnumDevicesW",3,0,0,0x0},{"rasapi32.dll","RasEnumEntriesA",5,0,0,0x0},{"rasapi32.dll","RasEnumEntriesW",5,0,0,0x0},
        {"rasapi32.dll","RasGetAutodialAddressA",5,0,0,0x0},{"rasapi32.dll","RasGetAutodialAddressW",5,0,0,0x0},{"rasapi32.dll","RasGetAutodialEnableA",2,0,0,0x1},{"rasapi32.dll","RasGetAutodialEnableW",2,0,0,0x1},
        {"rasapi32.dll","RasGetAutodialParamA",3,0,0,0x1},{"rasapi32.dll","RasGetAutodialParamW",3,0,0,0x1},{"rasapi32.dll","RasGetConnectStatusA",2,0,0,0x0},{"rasapi32.dll","RasGetConnectStatusW",2,0,0,0x0},
        {"rasapi32.dll","RasGetConnectionStatistics",2,0,0,0x0},{"rasapi32.dll","RasClearConnectionStatistics",1,0,0,0x0},
        {"rasapi32.dll","RasGetCountryInfoA",2,0,0,0x0},{"rasapi32.dll","RasGetCountryInfoW",2,0,0,0x0},{"rasapi32.dll","RasGetCredentialsA",3,0,0,0x0},
        {"rasapi32.dll","RasGetCredentialsW",3,0,0,0x0},{"rasapi32.dll","RasGetSubEntryHandleA",3,0,0,0x2},{"rasapi32.dll","RasGetSubEntryHandleW",3,0,0,0x2},
        {"rasapi32.dll","RasGetSubEntryPropertiesA",7,0,0,0x4},{"rasapi32.dll","RasGetSubEntryPropertiesW",7,0,0,0x4},
        {"rasapi32.dll","RasGetEntryDialParamsA",3,0,0,0x0},{"rasapi32.dll","RasGetEntryDialParamsW",3,0,0,0x0},{"rasapi32.dll","RasGetEntryPropertiesA",6,0,0,0x0},
        {"rasapi32.dll","RasGetEntryPropertiesW",6,0,0,0x0},{"rasapi32.dll","RasGetErrorStringA",3,0,0,0x5},{"rasapi32.dll","RasGetErrorStringW",3,0,0,0x5},{"rasapi32.dll","RasGetLinkStatistics",3,0,0,0x2},
        {"rasapi32.dll","RasGetProjectionInfoA",4,0,0,0x0},{"rasapi32.dll","RasGetProjectionInfoW",4,0,0,0x0},{"rasapi32.dll","RasHangUpA",1,0,0,0x1},{"rasapi32.dll","RasHangUpW",1,0,0,0x1},
        {"rasapi32.dll","RasRenameEntryA",3,0,0,0x0},{"rasapi32.dll","RasRenameEntryW",3,0,0,0x0},{"rasapi32.dll","RasSetAutodialAddressA",5,0,0,0x1a},{"rasapi32.dll","RasSetAutodialAddressW",5,0,0,0x1a},
        {"rasapi32.dll","RasSetAutodialEnableA",2,0,0,0x3},{"rasapi32.dll","RasSetAutodialEnableW",2,0,0,0x3},{"rasapi32.dll","RasSetAutodialParamA",3,0,0,0x5},{"rasapi32.dll","RasSetAutodialParamW",3,0,0,0x5},
        {"rasapi32.dll","RasSetCredentialsA",4,0,0,0x8},{"rasapi32.dll","RasSetCredentialsW",4,0,0,0x8},{"rasapi32.dll","RasSetCustomAuthDataA",4,0,0,0x8},{"rasapi32.dll","RasSetCustomAuthDataW",4,0,0,0x8},
        {"rasapi32.dll","RasSetEntryDialParamsA",3,0,0,0x4},{"rasapi32.dll","RasSetEntryDialParamsW",3,0,0,0x4},{"rasapi32.dll","RasSetEntryPropertiesA",6,0,0,0x28},{"rasapi32.dll","RasSetEntryPropertiesW",6,0,0,0x28},
        {"rasapi32.dll","RasSetSubEntryPropertiesA",7,0,0,0x54},{"rasapi32.dll","RasSetSubEntryPropertiesW",7,0,0,0x54},{"rasapi32.dll","RasValidateEntryNameA",2,0,0,0x0},{"rasapi32.dll","RasValidateEntryNameW",2,0,0,0x0},
        {"tapi32.dll","lineAccept",3,0,0,0x5},{"tapi32.dll","lineAddProvider",3,0,0,0x2},{"tapi32.dll","lineAddProviderA",3,0,0,0x2},{"tapi32.dll","lineAddProviderW",3,0,0,0x2},
        {"tapi32.dll","lineAddToConference",2,0,0,0x3},{"tapi32.dll","lineAnswer",3,0,0,0x5},{"tapi32.dll","lineBlindTransfer",3,0,0,0x5},{"tapi32.dll","lineBlindTransferA",3,0,0,0x5},
        {"tapi32.dll","lineClose",1,0,0,0x1},{"tapi32.dll","lineCompleteCall",4,0,0,0xd},{"tapi32.dll","lineCompleteTransfer",4,0,0,0xb},{"tapi32.dll","lineConfigDialog",3,0,0,0x3},
        {"tapi32.dll","lineConfigDialogA",3,0,0,0x3},{"tapi32.dll","lineConfigDialogW",3,0,0,0x3},{"tapi32.dll","lineConfigDialogEdit",6,0,0,0x13},{"tapi32.dll","lineConfigDialogEditA",6,0,0,0x13},
        {"tapi32.dll","lineConfigProvider",2,0,0,0x3},{"tapi32.dll","lineDeallocateCall",1,0,0,0x1},{"tapi32.dll","lineDevSpecific",5,0,0,0x17},{"tapi32.dll","lineDevSpecificFeature",4,0,0,0xb},
        {"tapi32.dll","lineDial",3,0,0,0x5},{"tapi32.dll","lineDialA",3,0,0,0x5},{"tapi32.dll","lineDialW",3,0,0,0x5},{"tapi32.dll","lineDrop",3,0,0,0x5},
        {"tapi32.dll","lineForward",7,0,0,0x17},{"tapi32.dll","lineForwardA",7,0,0,0x17},{"tapi32.dll","lineGatherDigits",7,0,0,0x6b},{"tapi32.dll","lineGatherDigitsA",7,0,0,0x6b},
        {"tapi32.dll","lineGenerateDigits",4,0,0,0xb},{"tapi32.dll","lineGenerateDigitsA",4,0,0,0xb},{"tapi32.dll","lineGenerateTone",5,0,0,0xf},{"tapi32.dll","lineGetAddressCaps",6,0,0,0x1f},
        {"tapi32.dll","lineGetAddressCapsA",6,0,0,0x1f},{"tapi32.dll","lineGetAddressID",5,0,0,0x15},{"tapi32.dll","lineGetAddressIDA",5,0,0,0x15},{"tapi32.dll","lineGetAddressStatus",3,0,0,0x3},
        {"tapi32.dll","lineGetAddressStatusA",3,0,0,0x3},{"tapi32.dll","lineGetAppPriority",6,0,0,0xa},{"tapi32.dll","lineGetAppPriorityA",6,0,0,0xa},{"tapi32.dll","lineGetCallInfo",2,0,0,0x1},
        {"tapi32.dll","lineGetCallInfoA",2,0,0,0x1},{"tapi32.dll","lineGetCallInfoW",2,0,0,0x1},{"tapi32.dll","lineGetCallStatus",2,0,0,0x1},{"tapi32.dll","lineGetConfRelatedCalls",2,0,0,0x1},
        {"tapi32.dll","lineGetCountry",3,0,0,0x3},{"tapi32.dll","lineGetCountryA",3,0,0,0x3},{"tapi32.dll","lineGetCountryW",3,0,0,0x3},{"tapi32.dll","lineGetDevCaps",5,0,0,0xf},
        {"tapi32.dll","lineGetDevCapsA",5,0,0,0xf},{"tapi32.dll","lineGetDevCapsW",5,0,0,0xf},{"tapi32.dll","lineGetDevConfig",3,0,0,0x1},{"tapi32.dll","lineGetDevConfigA",3,0,0,0x1},
        {"tapi32.dll","lineGetDevConfigW",3,0,0,0x1},{"tapi32.dll","lineGetID",6,0,0,0xf},{"tapi32.dll","lineGetIDA",6,0,0,0xf},{"tapi32.dll","lineGetIDW",6,0,0,0xf},
        {"tapi32.dll","lineGetIcon",3,0,0,0x1},{"tapi32.dll","lineGetIconA",3,0,0,0x1},{"tapi32.dll","lineGetIconW",3,0,0,0x1},{"tapi32.dll","lineGetLineDevStatus",2,0,0,0x1},
        {"tapi32.dll","lineGetLineDevStatusA",2,0,0,0x1},{"tapi32.dll","lineGetMessage",3,0,0,0x5},{"tapi32.dll","lineGetNewCalls",4,0,0,0x7},{"tapi32.dll","lineGetNumRings",3,0,0,0x3},
        {"tapi32.dll","lineGetProviderList",2,0,0,0x1},{"tapi32.dll","lineGetProviderListA",2,0,0,0x1},{"tapi32.dll","lineGetProviderListW",2,0,0,0x1},{"tapi32.dll","lineGetRequest",3,0,0,0x3},
        {"tapi32.dll","lineGetRequestA",3,0,0,0x3},{"tapi32.dll","lineGetStatusMessages",3,0,0,0x1},{"tapi32.dll","lineGetTranslateCaps",3,0,0,0x3},{"tapi32.dll","lineGetTranslateCapsA",3,0,0,0x3},
        {"tapi32.dll","lineGetTranslateCapsW",3,0,0,0x2},{"tapi32.dll","lineHandoff",3,0,0,0x5},{"tapi32.dll","lineHandoffA",3,0,0,0x5},{"tapi32.dll","lineHold",1,0,0,0x1},
        {"tapi32.dll","lineInitialize",5,0,0,0x2},{"tapi32.dll","lineInitializeExA",7,0,0,0x2},{"tapi32.dll","lineInitializeExW",7,0,0,0x2},{"tapi32.dll","lineMakeCall",5,0,0,0x9},
        {"tapi32.dll","lineMakeCallA",5,0,0,0x9},{"tapi32.dll","lineMakeCallW",5,0,0,0x9},{"tapi32.dll","lineMonitorDigits",2,0,0,0x3},{"tapi32.dll","lineMonitorMedia",2,0,0,0x3},
        {"tapi32.dll","lineMonitorTones",3,0,0,0x5},{"tapi32.dll","lineNegotiateAPIVersion",6,0,0,0xf},{"tapi32.dll","lineNegotiateExtVersion",6,0,0,0x1f},{"tapi32.dll","lineOpen",9,0,0,0xfb},
        {"tapi32.dll","lineOpenA",9,0,0,0xfb},{"tapi32.dll","lineOpenW",9,0,0,0xfb},{"tapi32.dll","linePark",4,0,0,0x3},{"tapi32.dll","lineParkA",4,0,0,0x3},
        {"tapi32.dll","linePickup",5,0,0,0x3},{"tapi32.dll","linePickupA",5,0,0,0x3},{"tapi32.dll","linePrepareAddToConference",3,0,0,0x1},{"tapi32.dll","linePrepareAddToConferenceA",3,0,0,0x1},
        {"tapi32.dll","lineRedirect",3,0,0,0x5},{"tapi32.dll","lineRedirectA",3,0,0,0x5},{"tapi32.dll","lineRegisterRequestRecipient",4,0,0,0xf},{"tapi32.dll","lineReleaseUserUserInfo",1,0,0,0x1},
        {"tapi32.dll","lineRemoveFromConference",1,0,0,0x1},{"tapi32.dll","lineRemoveProvider",2,0,0,0x3},{"tapi32.dll","lineSecureCall",1,0,0,0x1},{"tapi32.dll","lineSendUserUserInfo",3,0,0,0x5},
        {"tapi32.dll","lineSetAppPriority",6,0,0,0x2a},{"tapi32.dll","lineSetAppPriorityA",6,0,0,0x2a},{"tapi32.dll","lineSetAppSpecific",2,0,0,0x3},{"tapi32.dll","lineSetCallParams",5,0,0,0xf},
        {"tapi32.dll","lineSetCallPrivilege",2,0,0,0x3},{"tapi32.dll","lineSetCurrentLocation",2,0,0,0x3},{"tapi32.dll","lineSetDevConfig",4,0,0,0x5},{"tapi32.dll","lineSetDevConfigA",4,0,0,0x5},
        {"tapi32.dll","lineSetDevConfigW",4,0,0,0x5},{"tapi32.dll","lineSetMediaControl",12,0,0,0xaaf},{"tapi32.dll","lineSetMediaMode",2,0,0,0x3},{"tapi32.dll","lineSetNumRings",3,0,0,0x7},
        {"tapi32.dll","lineSetStatusMessages",3,0,0,0x7},{"tapi32.dll","lineSetTerminal",7,0,0,0x7f},{"tapi32.dll","lineSetTollList",4,0,0,0xb},{"tapi32.dll","lineSetTollListA",4,0,0,0xb},
        {"tapi32.dll","lineSetupConference",6,0,0,0x13},{"tapi32.dll","lineSetupConferenceA",6,0,0,0x13},{"tapi32.dll","lineSetupTransfer",3,0,0,0x1},{"tapi32.dll","lineSetupTransferA",3,0,0,0x1},
        {"tapi32.dll","lineShutdown",1,0,0,0x1},{"tapi32.dll","lineSwapHold",2,0,0,0x3},{"tapi32.dll","lineTranslateAddress",7,0,0,0x37},{"tapi32.dll","lineTranslateAddressA",7,0,0,0x37},
        {"tapi32.dll","lineTranslateAddressW",7,0,0,0x37},{"tapi32.dll","lineTranslateDialog",5,0,0,0xf},{"tapi32.dll","lineTranslateDialogA",5,0,0,0xf},{"tapi32.dll","lineTranslateDialogW",5,0,0,0xf},
        {"tapi32.dll","lineUncompleteCall",2,0,0,0x3},{"tapi32.dll","lineUnhold",1,0,0,0x1},{"tapi32.dll","lineUnpark",4,0,0,0x3},{"tapi32.dll","lineUnparkA",4,0,0,0x3},
        {"tapi32.dll","phoneClose",1,0,0,0x1},{"tapi32.dll","phoneConfigDialog",3,0,0,0x3},{"tapi32.dll","phoneConfigDialogA",3,0,0,0x3},{"tapi32.dll","phoneDevSpecific",3,0,0,0x5},
        {"tapi32.dll","phoneGetButtonInfo",3,0,0,0x3},{"tapi32.dll","phoneGetButtonInfoA",3,0,0,0x3},{"tapi32.dll","phoneGetData",4,0,0,0xb},{"tapi32.dll","phoneGetDevCaps",5,0,0,0xf},
        {"tapi32.dll","phoneGetDevCapsA",5,0,0,0xf},{"tapi32.dll","phoneGetDisplay",2,0,0,0x1},{"tapi32.dll","phoneGetGain",3,0,0,0x3},{"tapi32.dll","phoneGetHookSwitch",2,0,0,0x1},
        {"tapi32.dll","phoneGetID",3,0,0,0x1},{"tapi32.dll","phoneGetIDA",3,0,0,0x1},{"tapi32.dll","phoneGetIcon",3,0,0,0x1},{"tapi32.dll","phoneGetIconA",3,0,0,0x1},
        {"tapi32.dll","phoneGetLamp",3,0,0,0x3},{"tapi32.dll","phoneGetMessage",3,0,0,0x5},{"tapi32.dll","phoneGetRing",3,0,0,0x1},{"tapi32.dll","phoneGetStatus",2,0,0,0x1},
        {"tapi32.dll","phoneGetStatusA",2,0,0,0x1},{"tapi32.dll","phoneGetStatusMessages",4,0,0,0x1},{"tapi32.dll","phoneGetVolume",3,0,0,0x3},{"tapi32.dll","phoneInitialize",5,0,0,0x2},
        {"tapi32.dll","phoneInitializeExA",7,0,0,0x2},{"tapi32.dll","phoneInitializeExW",7,0,0,0x2},{"tapi32.dll","phoneNegotiateAPIVersion",6,0,0,0xf},{"tapi32.dll","phoneNegotiateExtVersion",6,0,0,0x1f},
        {"tapi32.dll","phoneOpen",7,0,0,0x7b},{"tapi32.dll","phoneSetButtonInfo",3,0,0,0x3},{"tapi32.dll","phoneSetButtonInfoA",3,0,0,0x3},{"tapi32.dll","phoneSetData",4,0,0,0xb},
        {"tapi32.dll","phoneSetDisplay",5,0,0,0x17},{"tapi32.dll","phoneSetGain",3,0,0,0x7},{"tapi32.dll","phoneSetHookSwitch",3,0,0,0x7},{"tapi32.dll","phoneSetLamp",3,0,0,0x7},
        {"tapi32.dll","phoneSetRing",3,0,0,0x7},{"tapi32.dll","phoneSetStatusMessages",4,0,0,0xf},{"tapi32.dll","phoneSetVolume",3,0,0,0x7},{"tapi32.dll","phoneShutdown",1,0,0,0x1},
        {"tapi32.dll","tapiGetLocationInfo",2,0,0,0x0},{"tapi32.dll","tapiGetLocationInfoA",2,0,0,0x0},{"tapi32.dll","tapiGetLocationInfoW",2,0,0,0x0},{"tapi32.dll","tapiRequestMakeCall",4,0,0,0x0},
        {"tapi32.dll","tapiRequestMakeCallA",4,0,0,0x0},{"tapi32.dll","tapiRequestMakeCallW",4,0,0,0x0},{"tapi32.dll","tapiRequestDrop",2},
        {"tapi32.dll","tapiRequestMediaCall",10,0,0,0x30},{"tapi32.dll","tapiRequestMediaCallA",10,0,0,0x30},{"tapi32.dll","tapiRequestMediaCallW",10,0,0,0x30},
        {"ntdll.dll","NtConnectPort",8},{"ntdll.dll","ZwConnectPort",8},{"ntdll.dll","NtSecureConnectPort",9},{"ntdll.dll","ZwSecureConnectPort",9},{"ntdll.dll","NtAlpcConnectPort",11},
        {"ntdll.dll","ZwAlpcConnectPort",11},{"ntdll.dll","NtCreatePort",5},{"ntdll.dll","ZwCreatePort",5},{"ntdll.dll","NtAlpcCreatePort",3},{"ntdll.dll","ZwAlpcCreatePort",3},
        {"ntdll.dll","NtAcceptConnectPort",6},{"ntdll.dll","ZwAcceptConnectPort",6},{"ntdll.dll","NtCompleteConnectPort",1},{"ntdll.dll","ZwCompleteConnectPort",1},{"ntdll.dll","NtListenPort",2},
        {"ntdll.dll","ZwListenPort",2},{"ntdll.dll","NtReplyPort",2},{"ntdll.dll","ZwReplyPort",2},{"ntdll.dll","NtReplyWaitReceivePort",4},{"ntdll.dll","ZwReplyWaitReceivePort",4},
        {"ntdll.dll","NtReplyWaitReceivePortEx",5},{"ntdll.dll","ZwReplyWaitReceivePortEx",5},{"ntdll.dll","NtRequestWaitReplyPort",3},{"ntdll.dll","ZwRequestWaitReplyPort",3},{"ntdll.dll","NtReadRequestData",6},
        {"ntdll.dll","ZwReadRequestData",6},{"ntdll.dll","NtWriteRequestData",6},{"ntdll.dll","ZwWriteRequestData",6},{"ntdll.dll","NtImpersonateClientOfPort",2},{"ntdll.dll","ZwImpersonateClientOfPort",2},
        {"ntdll.dll","NtRegisterThreadTerminatePort",1},{"ntdll.dll","ZwRegisterThreadTerminatePort",1},{"ntdll.dll","NtAlpcAcceptConnectPort",9},{"ntdll.dll","ZwAlpcAcceptConnectPort",9},{"ntdll.dll","NtAlpcDisconnectPort",2},
        {"ntdll.dll","ZwAlpcDisconnectPort",2},{"ntdll.dll","NtAlpcImpersonateClientOfPort",3},{"ntdll.dll","ZwAlpcImpersonateClientOfPort",3},{"ntdll.dll","NtAlpcSendWaitReceivePort",8},{"ntdll.dll","ZwAlpcSendWaitReceivePort",8},
        {"ntdll.dll","NtQueryEaFile",9},{"ntdll.dll","ZwQueryEaFile",9},{"ntdll.dll","NtSetEaFile",4},{"ntdll.dll","ZwSetEaFile",4},{"ntdll.dll","NtQueueApcThreadEx2",7},
        {"ntdll.dll","ZwQueueApcThreadEx2",7},{"ntdll.dll","NtSetIoCompletionEx",6},{"ntdll.dll","ZwSetIoCompletionEx",6},{"ntdll.dll","NtNotifyChangeMultipleKeys",12},{"ntdll.dll","ZwNotifyChangeMultipleKeys",12},
        {"ntdll.dll","NtLoadKeyEx",8},{"ntdll.dll","ZwLoadKeyEx",8},{"ntdll.dll","NtRaiseHardError",6},{"ntdll.dll","ZwRaiseHardError",6},{"ntdll.dll","NtSystemDebugControl",6},
        {"ntdll.dll","ZwSystemDebugControl",6},{"ntdll.dll","NtCreateToken",13},{"ntdll.dll","ZwCreateToken",13},{"ntdll.dll","RtlpQueryDefaultUILanguage",2},{"ntdll.dll","RtlUserThreadStart",2},
        {"ntdll.dll","RtlAssert",4},
        {"netapi32.dll","DsEnumerateDomainTrustsA",4,0,0,2},{"netapi32.dll","DsEnumerateDomainTrustsW",4,0,0,2},{"netapi32.dll","DsGetDcOpenA",7,0,0,0x22},{"netapi32.dll","DsGetDcOpenW",7,0,0,0x22},
        {"netapi32.dll","Netbios",1},{"user32.dll","LockWorkStation",0},{"user32.dll","SendIMEMessageExA",2},{"user32.dll","SendIMEMessageExW",2},
        {"user32.dll","SetProcessLaunchForegroundPolicy",2,0,0,3},{"user32.dll","GetAppCompatFlags2",1},{"setupapi.dll","SetupDiGetClassRegistryPropertyW",8,0,0,0x12},
        {"ws2_32.dll","WSCInstallProvider",5,0,0,8},{"ws2_32.dll","WSCInstallProvider64_32",5,0,0,8},{"ws2_32.dll","WSCDeinstallProvider",2},{"ws2_32.dll","WSCGetProviderInfo",6,0,0,0x12},
        {"ws2_32.dll","WSCEnableNSProvider",2,0,0,2},{"ws2_32.dll","WSCInstallNameSpace",5,0,0,0xc},{"ws2_32.dll","WSCUnInstallNameSpace",1},
        {"ws2_32.dll","WSAGetQOSByName",3},{"ws2_32.dll","WSANSPIoctl",8,0,0,0x2a},{"ws2_32.dll","WPUCompleteOverlappedRequest",5,0,0,0xc},
        {"kernel32.dll","CommConfigDialogA",3},{"kernel32.dll","CommConfigDialogW",3},{"kernel32.dll","SetConsoleIcon",1},{"kernel32.dll","SetConsoleKeyShortcuts",4,0,0,0xb},
        {"kernel32.dll","GetHandleContext",1},{"kernel32.dll","SetHandleContext",2},{"kernel32.dll","LoadAppInitDlls",0},{"kernel32.dll","SetCPGlobal",1,0,0,1},
        {"kernel32.dll","SetCachedSigningLevel",4,0,0,6},{"kernel32.dll","RegisterWaitForInputIdle",1},
        {"secur32.dll","GetComputerObjectNameA",3,0,0,1},{"secur32.dll","GetComputerObjectNameW",3,0,0,1},{"secur32.dll","TranslateNameA",5,0,0,6},{"secur32.dll","TranslateNameW",5,0,0,6},
        {"pdh.dll","PdhBindInputDataSourceA",2},{"pdh.dll","PdhBindInputDataSourceW",2},{"pdh.dll","PdhGetLogFileTypeA",2},{"pdh.dll","PdhGetLogFileTypeW",2},
        {"shcore.dll","GetFeatureEnabledState",2,0,0,3},{"shcore.dll","RecordFeatureUsage",4,0,0,7},{"shcore.dll","SubscribeFeatureStateChangeNotification",3},
        {"advapi32.dll","NotifyBootConfigStatus",1,0,0,1},{"advapi32.dll","SetServiceBits",4,0,0,0xe},{"advapi32.dll","QueryWindows31FilesMigration",1,0,0,1},
        {"advapi32.dll","SynchronizeWindows31FilesAndWindowsNTRegistry",4,0,0,0xf},{"advapi32.dll","LsaSetSecret",3},{"user32.dll","RegisterTouchHitTestingWindow",2,0,0,2},
        {"user32.dll","EvaluateProximityToRect",3},{"user32.dll","EvaluateProximityToPolygon",4,0,0,1},{"user32.dll","PackTouchHitTestingProximityEvaluation",2},
        {"clusapi.dll","GetNodeClusterState",2},{"clusapi.dll","OpenCluster",1},{"clusapi.dll","CloseCluster",1},{"clusapi.dll","ClusterOpenEnum",2,0,0,2},
        {"clusapi.dll","ClusterEnum",5,0,0,2},{"clusapi.dll","ClusterCloseEnum",1},{"clusapi.dll","GetClusterInformation",4},
        {"resutils.dll","ClusWorkerCheckTerminate",1},{"resutils.dll","ClusWorkerCreate",3},{"resutils.dll","ClusWorkerTerminate",1},{"resutils.dll","ResUtilAddUnknownProperties",6,0,0,0x8},
        {"resutils.dll","ResUtilCreateDirectoryTree",1},{"resutils.dll","ResUtilDupParameterBlock",3},{"resutils.dll","ResUtilDupString",1},{"resutils.dll","ResUtilEnumPrivateProperties",5,0,0,0x4},
        {"resutils.dll","ResUtilEnumProperties",5,0,0,0x4},{"resutils.dll","ResUtilEnumResources",4},{"resutils.dll","ResUtilEnumResourcesEx",5},{"resutils.dll","ResUtilExpandEnvironmentStrings",1},
        {"resutils.dll","ResUtilFindBinaryProperty",5,0,0,0x2},{"resutils.dll","ResUtilFindDependentDiskResourceDriveLetter",4},{"resutils.dll","ResUtilFindDwordProperty",4,0,0,0x2},
        {"resutils.dll","ResUtilFindExpandSzProperty",4,0,0,0x2},{"resutils.dll","ResUtilFindExpandedSzProperty",4,0,0,0x2},{"resutils.dll","ResUtilFindLongProperty",4,0,0,0x2},
        {"resutils.dll","ResUtilFindMultiSzProperty",5,0,0,0x2},{"resutils.dll","ResUtilFindSzProperty",4,0,0,0x2},{"resutils.dll","ResUtilFreeEnvironment",1},
        {"resutils.dll","ResUtilFreeParameterBlock",3},{"resutils.dll","ResUtilGetAllProperties",6,0,0,0x8},{"resutils.dll","ResUtilGetBinaryProperty",7,0,0,0x10},
        {"resutils.dll","ResUtilGetBinaryValue",4},{"resutils.dll","ResUtilGetCoreClusterResources",4},{"resutils.dll","ResUtilGetDwordProperty",7,0,0,0x1c},
        {"resutils.dll","ResUtilGetDwordValue",4,0,0,0x8},{"resutils.dll","ResUtilGetEnvironmentWithNetName",1},{"resutils.dll","ResUtilGetMultiSzProperty",7,0,0,0x10},
        {"resutils.dll","ResUtilGetPrivateProperties",5,0,0,0x4},{"resutils.dll","ResUtilGetProperties",6,0,0,0x8},{"resutils.dll","ResUtilGetPropertiesToParameterBlock",5,0,0,0x8},
        {"resutils.dll","ResUtilGetProperty",4},{"resutils.dll","ResUtilGetPropertyFormats",5,0,0,0x4},{"resutils.dll","ResUtilGetPropertySize",4},{"resutils.dll","ResUtilGetResourceDependency",2},
        {"resutils.dll","ResUtilGetResourceDependencyByClass",4,0,0,0x8},{"resutils.dll","ResUtilGetResourceDependencyByName",4,0,0,0x8},{"resutils.dll","ResUtilGetResourceDependentIPAddressProps",7},
        {"resutils.dll","ResUtilGetResourceName",3},{"resutils.dll","ResUtilGetResourceNameDependency",2},{"resutils.dll","ResUtilGetSzProperty",5},{"resutils.dll","ResUtilGetSzValue",2},
        {"resutils.dll","ResUtilIsPathValid",1},{"resutils.dll","ResUtilIsResourceClassEqual",2},{"resutils.dll","ResUtilPropertyListFromParameterBlock",6},
        {"resutils.dll","ResUtilResourceTypesEqual",2},{"resutils.dll","ResUtilResourcesEqual",2},{"resutils.dll","ResUtilSetBinaryValue",6,0,0,0x8},{"resutils.dll","ResUtilSetDwordValue",4,0,0,0x4},
        {"resutils.dll","ResUtilSetExpandSzValue",4},{"resutils.dll","ResUtilSetMultiSzValue",6,0,0,0x8},{"resutils.dll","ResUtilSetPrivatePropertyList",3,0,0,0x4},
        {"resutils.dll","ResUtilSetPropertyParameterBlock",7,0,0,0x20},{"resutils.dll","ResUtilSetPropertyParameterBlockEx",8,0,0,0x60},{"resutils.dll","ResUtilSetPropertyTable",7,0,0,0x28},
        {"resutils.dll","ResUtilSetPropertyTableEx",8,0,0,0x68},{"resutils.dll","ResUtilSetResourceServiceEnvironment",4},{"resutils.dll","ResUtilSetResourceServiceStartParameters",5},
        {"resutils.dll","ResUtilSetSzValue",4},{"resutils.dll","ResUtilSetUnknownProperties",4,0,0,0x8},{"resutils.dll","ResUtilStartResourceService",2},
        {"resutils.dll","ResUtilStopResourceService",1},{"resutils.dll","ResUtilStopService",1},{"resutils.dll","ResUtilTerminateServiceProcessFromResDll",5,0,0,0x3},
        {"resutils.dll","ResUtilVerifyPrivatePropertyList",2,0,0,0x2},{"resutils.dll","ResUtilVerifyPropertyTable",6,0,0,0x14},{"resutils.dll","ResUtilVerifyResourceService",1},
        {"resutils.dll","ResUtilVerifyService",1},
        {"fwpuclnt.dll","FwpmEngineOpen0",5,0,0,2},{"fwpuclnt.dll","WSASetSocketSecurity",5,0,0,0x4},{"fwpuclnt.dll","WSAQuerySocketSecurity",7,0,0,0x4},
        {"fwpuclnt.dll","WSASetSocketPeerTargetName",5,0,0,0x4},{"fwpuclnt.dll","WSAImpersonateSocketPeer",3,0,0,0x4},{"fwpuclnt.dll","WSARevertImpersonation",0},{"fwpuclnt.dll","FwpmEngineClose0",1},{"fwpuclnt.dll","FwpmFilterAdd0",4},{"fwpuclnt.dll","FwpmFilterCreateEnumHandle0",3},
        {"fwpuclnt.dll","FwpmFilterDestroyEnumHandle0",2},{"fwpuclnt.dll","FwpmFilterEnum0",5,0,0,4},{"fwpuclnt.dll","FwpmFreeMemory0",1},{"fwpuclnt.dll","FwpmSubLayerAdd0",3},{"fwpuclnt.dll","FwpmSubLayerGetByKey0",3},
        {"mprapi.dll","MprAdminGetErrorString",2,0,0,1},{"mprapi.dll","MprAdminIsServiceRunning",1},{"mprapi.dll","MprConfigServerConnect",2},
        {"bluetoothapis.dll","BluetoothAuthenticateDeviceEx",5,0,0,0x10},{"bluetoothapis.dll","BluetoothRegisterForAuthenticationEx",4},{"bluetoothapis.dll","BluetoothRemoveDevice",1},
        {"bluetoothapis.dll","BluetoothSendAuthenticationResponseEx",2},{"bluetoothapis.dll","BluetoothUnregisterAuthentication",1},
        {"wlanapi.dll","WlanHostedNetworkQueryProperty",6,0,0,2},{"wlanapi.dll","WlanHostedNetworkQuerySecondaryKey",7},{"wlanapi.dll","WlanHostedNetworkQueryStatus",3},
        {"newdev.dll","InstallNewDevice",3},{"newdev.dll","InstallSelectedDriver",5,0,0,8},{"newdev.dll","UpdateDriverForPlugAndPlayDevicesA",5,0,0,8},{"newdev.dll","UpdateDriverForPlugAndPlayDevicesW",5,0,0,8},
        {"traffic.dll","TcRegisterClient",4,0,0,1},{"traffic.dll","TcDeregisterClient",1},{"sas.dll","SendSAS",1},
        {"virtdisk.dll","OpenVirtualDisk",6,0,0,0xc},{"virtdisk.dll","DetachVirtualDisk",3,0,0,6},{"virtdisk.dll","GetStorageDependencyInformation",5,0,0,6},
        {"credui.dll","CredUIInitControls",0},{"credui.dll","CredUIReadSSOCredA",2},{"credui.dll","CredUIReadSSOCredW",2},{"credui.dll","CredUIStoreSSOCredA",4,0,0,8},{"credui.dll","CredUIStoreSSOCredW",4,0,0,8},
        // mspatcha.dll（patchapi.h）：PA19 修補套用、測試與簽章（mspatcha_apply.inc）。
        {"mspatcha.dll","ApplyPatchToFileA",4,0,0,0x8},{"mspatcha.dll","ApplyPatchToFileW",4,0,0,0x8},{"mspatcha.dll","ApplyPatchToFileExA",6,0,0,0x8},
        {"mspatcha.dll","ApplyPatchToFileExW",6,0,0,0x8},{"mspatcha.dll","ApplyPatchToFileByHandles",4,0,0,0x8},{"mspatcha.dll","ApplyPatchToFileByHandlesEx",6,0,0,0x8},
        {"mspatcha.dll","ApplyPatchToFileByBuffers",11,0,0,0x12a},{"mspatcha.dll","TestApplyPatchToFileA",3,0,0,0x4},{"mspatcha.dll","TestApplyPatchToFileW",3,0,0,0x4},
        {"mspatcha.dll","TestApplyPatchToFileByHandles",3,0,0,0x4},{"mspatcha.dll","TestApplyPatchToFileByBuffers",6,0,0,0x2a},
        {"mspatcha.dll","GetFilePatchSignatureA",9,0,0,0xaa},{"mspatcha.dll","GetFilePatchSignatureW",9,0,0,0xaa},{"mspatcha.dll","GetFilePatchSignatureByHandle",9,0,0,0xaa},
        {"mspatcha.dll","GetFilePatchSignatureByBuffer",10,0,0,0x156},
        {"setupapi.dll","DriverStoreAddDriverPackageA",6,0,0,8},{"setupapi.dll","DriverStoreAddDriverPackageW",6,0,0,8},{"setupapi.dll","DriverStoreDeleteDriverPackageA",3},{"setupapi.dll","DriverStoreDeleteDriverPackageW",3},
        {"setupapi.dll","DriverStoreFindDriverPackageA",7,0,0,8},{"setupapi.dll","DriverStoreFindDriverPackageW",7,0,0,8},
        {"setupapi.dll","SetupDiCreateDeviceInterfaceA",6,0,0,0x10},{"setupapi.dll","SetupDiCreateDeviceInterfaceW",6,0,0,0x10},{"setupapi.dll","SetupDiCreateDeviceInterfaceRegKeyA",6,0,0,0xc},{"setupapi.dll","SetupDiCreateDeviceInterfaceRegKeyW",6,0,0,0xc},
        {"setupapi.dll","SetupDiDeleteDeviceInterfaceRegKey",3,0,0,4},{"setupapi.dll","SetupDiRemoveDeviceInterface",2},{"setupapi.dll","SetupDiInstallClassA",4,0,0,4},{"setupapi.dll","SetupDiInstallClassW",4,0,0,4},
        {"setupapi.dll","SetupDiInstallDevice",2},{"setupapi.dll","SetupDiInstallDeviceInterfaces",2},{"setupapi.dll","SetupDiInstallDriverFiles",2},{"setupapi.dll","SetupDiRegisterCoDeviceInstallers",2},
        {"shell32.dll","Control_FillCache_RunDLL",4,0,0,0xc},{"shell32.dll","Control_FillCache_RunDLLA",4,0,0,0xc},{"shell32.dll","Control_FillCache_RunDLLW",4,0,0,0xc},
        {"mapi32.dll","MAPISendDocuments",5,0,0,0x11},{"mapi32.dll","MAPILogon",6,0,0,0x19},{"mapi32.dll","MAPILogoff",4,0,0,0xe},{"mapi32.dll","MAPISaveMail",6,0,0,0x1a},
        {"mapi32.dll","MAPIReadMail",6,0,0,0x1a},{"mapi32.dll","MAPIFindNext",7,0,0,0x32},{"mapi32.dll","MAPIDeleteMail",5,0,0,0x1a},{"mapi32.dll","MAPIAddress",11,0,0,0x1aa},
        {"mapi32.dll","MAPIDetails",5,0,0,0x1a},{"mapi32.dll","MAPIResolveName",6,0,0,0x1a},{"mapi32.dll","MAPISendMailW",5,0,0,0x1a},{"mapi32.dll","MAPISendMail",5,0,0,0x1a},
        {"mapi32.dll","cmc_query_configuration",4,0,0,3},{"mapi32.dll","FGetComponentPath",5,0,0,0x18},
        {"mapi32.dll","cmc_logon",9,0,0,0x70},{"mapi32.dll","cmc_logoff",4,0,0,0x7},{"mapi32.dll","cmc_send",5,0,0,0xd},{"mapi32.dll","cmc_send_documents",8,0,0,0x88},
        {"mapi32.dll","cmc_act_on",6,0,0,0x1d},{"mapi32.dll","cmc_list",8,0,0,0x25},{"mapi32.dll","cmc_read",6,0,0,0x15},{"mapi32.dll","cmc_look_up",7,0,0,0xd},
        {"mapi32.dll","ScMAPIXFromCMC",4,0,0,0x3},{"mapi32.dll","ScMAPIXFromSMAPI",4,0,0,0x2},
        {"wsdapi.dll","WSDXMLAddChild",2},{"wsdapi.dll","WSDXMLAddSibling",2},{"wsdapi.dll","WSDXMLBuildAnyForSingleElement",3},{"wsdapi.dll","WSDXMLCleanupElement",1},{"wsdapi.dll","WSDXMLGetValueFromAny",4},
        {"ntdll.dll","NtOpenIoCompletion",3,0,0,2},{"ntdll.dll","ZwOpenIoCompletion",3,0,0,2},{"ntdll.dll","NtQuerySystemEnvironmentValue",4,0,0,4},{"ntdll.dll","ZwQuerySystemEnvironmentValue",4,0,0,4},
        {"ntdll.dll","NtQuerySystemEnvironmentValueEx",5},{"ntdll.dll","ZwQuerySystemEnvironmentValueEx",5},{"ntdll.dll","NtSetDebugFilterState",3,0,0,7},{"ntdll.dll","ZwSetDebugFilterState",3,0,0,7},
        {"ntdll.dll","NtSetDefaultLocale",2,0,0,3},{"ntdll.dll","ZwSetDefaultLocale",2,0,0,3},{"ntdll.dll","NtSetDefaultUILanguage",1,0,0,1},{"ntdll.dll","ZwSetDefaultUILanguage",1,0,0,1},
        {"ntdll.dll","NtSetIntervalProfile",2,0,0,3},{"ntdll.dll","ZwSetIntervalProfile",2,0,0,3},{"ntdll.dll","NtSetSystemInformation",3,0,0,5},{"ntdll.dll","ZwSetSystemInformation",3,0,0,5},
        {"ntdll.dll","NtTraceControl",6,0,0,0x35},{"ntdll.dll","ZwTraceControl",6,0,0,0x35},{"ntdll.dll","NtCreateLowBoxToken",9,0,0,0xa4},{"ntdll.dll","ZwCreateLowBoxToken",9,0,0,0xa4},
        {"ntdll.dll","RtlSetUserValueHeap",4,0,0,2},{"ntdll.dll","RtlGetUserInfoHeap",5,0,0,2},{"ntdll.dll","RtlSetUserFlagsHeap",5,0,0,0x1a},
        {"crypt32.dll","CryptFindCertificateKeyProvInfo",3,0,0,2},
        {"slc.dll","SLOpen",1},{"slc.dll","SLClose",1},{"slc.dll","SLGetLicensingStatusInformation",6},{"slc.dll","SLGetWindowsInformation",4},{"slc.dll","SLGetWindowsInformationDWORD",2},{"slc.dll","SLGetInstalledSAMLicenseApplications",2},{"slc.dll","SLGetSAMLicense",3},
        {"slc.dll","SLInstallSAMLicense",3,0,0,0x2},{"slc.dll","SLUninstallSAMLicense",1},{"slc.dll","SLIsGenuineLocal",3},
        {"sppc.dll","SLGetGenuineInformation",5},{"sppc.dll","SLSetGenuineInformation",5,0,0,0xc},{"sppc.dll","SLIsGenuineLocalEx",3},
        {"sppc.dll","SLOpen",1},{"sppc.dll","SLClose",1},{"sppc.dll","SLGetLicensingStatusInformation",6},{"sppc.dll","SLPersistApplicationPolicies",3,0,0,4},
        {"winsta.dll","WinStationRegisterConsoleNotification",3,0,0,4},{"winsta.dll","WinStationUnRegisterConsoleNotification",2},
        {"winspool.drv","PerfOpen",1},{"winspool.drv","PerfClose",0},{"winspool.drv","PerfCollect",4},{"winspool.drv","StartDocDlgA",2},{"winspool.drv","StartDocDlgW",2},
        {"compstui.dll","CommonPropertySheetUIA",4},{"compstui.dll","CommonPropertySheetUIW",4},{"compstui.dll","GetCPSUIUserData",1},{"compstui.dll","SetCPSUIUserData",2},
        {"ninput.dll","CreateInteractionContext",1},{"ninput.dll","DestroyInteractionContext",1},{"ninput.dll","SetPropertyInteractionContext",3,0,0,6},{"ninput.dll","GetPropertyInteractionContext",3,0,0,2},
        {"ninput.dll","RegisterOutputCallbackInteractionContext",3},{"ninput.dll","SetInteractionConfigurationInteractionContext",3,0,0,2},{"ninput.dll","GetInteractionConfigurationInteractionContext",3,0,0,2},
        {"ninput.dll","RegisterOutputCallbackInteractionContext2",3},{"ninput.dll","ResetInteractionContext",1},{"ninput.dll","StopInteractionContext",1},
        {"ninput.dll","GetStateInteractionContext",3},{"ninput.dll","AddPointerInteractionContext",2,0,0,2},{"ninput.dll","RemovePointerInteractionContext",2,0,0,2},
        {"ninput.dll","ProcessPointerFramesInteractionContext",4,0,0,6},{"ninput.dll","BufferPointerPacketsInteractionContext",3,0,0,2},
        {"ninput.dll","ProcessBufferedPacketsInteractionContext",1},{"ninput.dll","ProcessInertiaInteractionContext",1},
        {"ninput.dll","SetInertiaParameterInteractionContext",3,0,0,6},{"ninput.dll","GetInertiaParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetCrossSlideParametersInteractionContext",3,0,0,2},{"ninput.dll","GetCrossSlideParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetTapParameterInteractionContext",3,0,0,6},{"ninput.dll","GetTapParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetHoldParameterInteractionContext",3,0,0,6},{"ninput.dll","GetHoldParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetTranslationParameterInteractionContext",3,0,0,6},{"ninput.dll","GetTranslationParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetMouseWheelParameterInteractionContext",3,0,0,6},{"ninput.dll","GetMouseWheelParameterInteractionContext",3,0,0,2},
        {"ninput.dll","SetPivotInteractionContext",4,0,0,0xe},
        {"ntdsapi.dll","DsBindA",3},{"ntdsapi.dll","DsBindW",3},{"ntdsapi.dll","DsCrackNamesA",7,0,0,0x1e},{"ntdsapi.dll","DsCrackNamesW",7,0,0,0x1e},{"ntdsapi.dll","DsServerRegisterSpnA",3,0,0,1},{"ntdsapi.dll","DsServerRegisterSpnW",3,0,0,1},
        {"fusion.dll","GetCachePath",3,0,0,1},{"fusion.dll","InitializeFusion",0},{"fusion.dll","ClearDownloadCache",0},
        {"msctf.dll","SetInputScope",2,0,0,3},{"msctf.dll","SetInputScopes",7,0,0,0x15},{"msctf.dll","SetInputScopeXML",2},{"msctf.dll","TF_InitMlngInfo",0},{"msctf.dll","TF_InvalidAssemblyListCacheIfExist",0},
        {"query.dll","CIState",3},{"query.dll","LoadIFilter",3},{"query.dll","BindIFilterFromStorage",3},{"query.dll","BindIFilterFromStream",3},{"query.dll","LocateCatalogsA",6,0,0,2},{"query.dll","LocateCatalogsW",6,0,0,2},
        {"schannel.dll","SslEmptyCacheA",2,0,0,2},{"schannel.dll","SslEmptyCacheW",2,0,0,2},{"schannel.dll","SslGenerateRandomBits",2,0,0,2},{"schannel.dll","SslGetMaximumKeySize",1,0,0,1},
        {"schannel.dll","SslCrackCertificate",4,0,0,6},{"schannel.dll","SslFreeCertificate",1},
        {"hlink.dll","HlinkIsShortcut",1},{"hlink.dll","HlinkTranslateURL",3,0,0,2},{"hlink.dll","HlinkGetSpecialReference",2,0,0,1},
        {"cryptdlg.dll","GetFriendlyNameOfCertA",3,0,0,4},{"cryptdlg.dll","GetFriendlyNameOfCertW",3,0,0,4},
        {"ieframe.dll","SetQueryNetSessionCount",1,0,0,1},{"shdocvw.dll","SetQueryNetSessionCount",1,0,0,1},{"shdocvw.dll","SoftwareUpdateMessageBox",4,0,0,4},{"shdocvw.dll","DoPrivacyDlg",4,0,0,8},{"ieframe.dll","IEGetWriteableHKCU",1},{"ieframe.dll","IERefreshElevationPolicy",0},
        {"inetcomm.dll","MimeOleSetCompatMode",1,0,0,1},
        {"mstask.dll","NetrJobEnum",5,0,0,4},{"mstask.dll","GetNetScheduleAccountInformation",3,0,0,2},{"mstask.dll","SetNetScheduleAccountInformation",3},
        {"mpr.dll","WNetSetConnectionA",3,0,0,2},{"mpr.dll","WNetSetConnectionW",3,0,0,2},{"mpr.dll","WNetDisconnectDialog",2,0,0,2},
        {"mpr.dll","WNetConnectionDialog1A",1},{"mpr.dll","WNetConnectionDialog1W",1},{"mpr.dll","WNetDisconnectDialog1A",1},{"mpr.dll","WNetDisconnectDialog1W",1},
        {"ctl3d32.dll","Ctl3dGetVer",0},{"ctl3d32.dll","Ctl3dSubclassDlg",2,0,0,2},{"ctl3d32.dll","Ctl3dSubclassCtl",1},{"ctl3d32.dll","Ctl3dCtlColor",2,0,0,2},{"ctl3d32.dll","Ctl3dEnabled",0},{"ctl3d32.dll","Ctl3dColorChange",0},
        {"ctl3d32.dll","Ctl3dRegister",1},
        {"ctl3d32.dll","Ctl3dUnregister",1},{"ctl3d32.dll","Ctl3dAutoSubclass",1},{"ctl3d32.dll","Ctl3dDlgProc",4,0,0,2},{"ctl3d32.dll","Ctl3dCtlColorEx",3,0,0,1},{"ctl3d32.dll","Ctl3dDlgFramePaint",4,0,0,2},{"ctl3d32.dll","Ctl3dSubclassDlgEx",2,0,0,2},
        {"ctl3d32.dll","Ctl3dWinIniChange",0},{"ctl3d32.dll","Ctl3dIsAutoSubclass",0},{"ctl3d32.dll","Ctl3dUnAutoSubclass",0},{"ctl3d32.dll","Ctl3dSubclassCtlEx",2,0,0,2},{"ctl3d32.dll","Ctl3dUnsubclassCtl",1},{"ctl3d32.dll","Ctl3dAutoSubclassEx",2,0,0,2},
        {"wintrust.dll","mscat32DllRegisterServer",0},
        {"wintrust.dll","mscat32DllUnregisterServer",0},{"wintrust.dll","mssip32DllRegisterServer",0},{"wintrust.dll","mssip32DllUnregisterServer",0},
        {"combase.dll","RoReportUnhandledError",1},{"combase.dll","RoGetServerActivatableClasses",3},
        {"win32u.dll","NtGdiSetLayout",3,0,0,6},
        {"fltlib.dll","FilterConnectCommunicationPort",6,0,0,0xa},{"fltlib.dll","FilterFindClose",1},{"fltlib.dll","FilterFindFirst",5,0,0,5},{"fltlib.dll","FilterLoad",1},{"fltlib.dll","FilterUnload",1},
        {"wldp.dll","WldpQueryWindowsLockdownMode",1},{"wldp.dll","WldpGetLockdownPolicy",3,0,0,4},{"wldp.dll","WldpIsDynamicCodePolicyEnabled",1},
        {"wnaspi32.dll","GetASPI32SupportInfo",0,0,0,0,true},{"wnaspi32.dll","SendASPI32Command",1,0,0,0,true},{"wnaspi32.dll","GetASPI32DLLVersion",0,0,0,0,true},
        {"wnaspi32.dll","TranslateASPI32Address",2,0,0,0,true},{"wnaspi32.dll","GetASPI32Buffer",1,0,0,0,true},{"wnaspi32.dll","FreeASPI32Buffer",1,0,0,0,true},
        {"ctapi32.dll","CT_init",2,0,0,3},{"ctapi32.dll","CT_data",7,0,0,9},{"ctapi32.dll","CT_close",1,0,0,1},
        {"httpapi.dll","HttpInitialize",3},{"httpapi.dll","HttpTerminate",2},{"httpapi.dll","HttpCreateHttpHandle",2},{"httpapi.dll","HttpCreateRequestQueue",5},{"httpapi.dll","HttpCloseRequestQueue",1},
        {"httpapi.dll","HttpCreateServerSession",3},{"httpapi.dll","HttpCloseServerSession",1,1U<<0},{"httpapi.dll","HttpCreateUrlGroup",3,1U<<0},{"httpapi.dll","HttpCloseUrlGroup",1,1U<<0},{"httpapi.dll","HttpSetServerSessionProperty",4,1U<<0},
        {"httpapi.dll","HttpSetUrlGroupProperty",4,1U<<0},{"httpapi.dll","HttpSetRequestQueueProperty",6},{"httpapi.dll","HttpAddUrl",3},{"httpapi.dll","HttpAddUrlToUrlGroup",4,(1U<<0)|(1U<<2)},{"httpapi.dll","HttpRemoveUrl",2},
        {"httpapi.dll","HttpRemoveUrlFromUrlGroup",3,1U<<0},{"httpapi.dll","HttpReceiveHttpRequest",7,1U<<1},{"httpapi.dll","HttpReceiveRequestEntityBody",7,1U<<1},{"httpapi.dll","HttpSendHttpResponse",10,1U<<1},{"httpapi.dll","HttpSendResponseEntityBody",10,1U<<1},
        {"httpapi.dll","HttpQueryServiceConfiguration",8},{"httpapi.dll","HttpDeleteServiceConfiguration",5},{"httpapi.dll","HttpSetServiceConfiguration",5},
        {"httpapi.dll","HttpQueryServerSessionProperty",5,1U<<0},{"httpapi.dll","HttpQueryUrlGroupProperty",5,1U<<0},{"httpapi.dll","HttpQueryRequestQueueProperty",7},
        {"httpapi.dll","HttpAddFragmentToCache",5},{"httpapi.dll","HttpReadFragmentFromCache",7},{"httpapi.dll","HttpFlushResponseCache",4},
        {"httpapi.dll","HttpCancelHttpRequest",3,1U<<1},{"httpapi.dll","HttpReceiveClientCertificate",7,1U<<1},{"httpapi.dll","HttpWaitForDisconnect",3,1U<<1},
        {"httpapi.dll","HttpShutdownRequestQueue",1},{"httpapi.dll","HttpWaitForDemandStart",2},
        {"spoolss.dll","InitializeRouter",0},{"spoolss.dll","IsLocalCall",0},{"spoolss.dll","SplIsUpgrade",0},{"spoolss.dll","SpoolerHasInitialized",0},
        {"spoolss.dll","WaitForSpoolerInitialization",0},{"spoolss.dll","ImpersonatePrinterClient",1},{"spoolss.dll","RevertToPrinterSelf",0},
        {"apphelp.dll","ApphelpCheckShellObject",3,0,0,2},{"apphelp.dll","ApphelpCheckInstallShieldPackage",2},{"apphelp.dll","ApphelpCheckMsiPackage",2},{"apphelp.dll","ShimFlushCache",4,0,0,8},
        {"apphelp.dll","SdbGetAppPatchDir",3,0,0,4},{"apphelp.dll","SdbGetPermLayerKeys",4,0,0,8},{"apphelp.dll","SdbSetPermLayerKeys",3,0,0,4},
        {"nddeapi.dll","NDdeShareAddA",5,0,0,0x12},{"nddeapi.dll","NDdeShareAddW",5,0,0,0x12},{"nddeapi.dll","NDdeShareDelA",3,0,0,0x4},{"nddeapi.dll","NDdeShareDelW",3,0,0,0x4},{"nddeapi.dll","NDdeShareEnumA",6,0,0,0xa},
        {"nddeapi.dll","NDdeShareEnumW",6,0,0,0xa},{"nddeapi.dll","NDdeShareGetInfoA",7,0,0,0x14},{"nddeapi.dll","NDdeShareGetInfoW",7,0,0,0x14},{"nddeapi.dll","NDdeShareSetInfoA",6,0,0,0x34},{"nddeapi.dll","NDdeShareSetInfoW",6,0,0,0x34},
        {"nddeapi.dll","NDdeGetErrorStringA",3,0,0,0x5},{"nddeapi.dll","NDdeGetErrorStringW",3,0,0,0x5},{"nddeapi.dll","NDdeIsValidShareNameA",1,0,0,0x0},{"nddeapi.dll","NDdeIsValidShareNameW",1,0,0,0x0},{"nddeapi.dll","NDdeIsValidAppTopicListA",1,0,0,0x0},
        {"nddeapi.dll","NDdeIsValidAppTopicListW",1,0,0,0x0},{"nddeapi.dll","NDdeGetShareSecurityA",6,0,0,0x14},{"nddeapi.dll","NDdeGetShareSecurityW",6,0,0,0x14},{"nddeapi.dll","NDdeSetShareSecurityA",4,0,0,0x4},{"nddeapi.dll","NDdeSetShareSecurityW",4,0,0,0x4},
        {"nddeapi.dll","NDdeGetTrustedShareA",5,0,0,0x0},{"nddeapi.dll","NDdeGetTrustedShareW",5,0,0,0x0},{"nddeapi.dll","NDdeSetTrustedShareA",3,0,0,0x4},{"nddeapi.dll","NDdeSetTrustedShareW",3,0,0,0x4},{"nddeapi.dll","NDdeTrustedShareEnumA",6,0,0,0xa},
        {"nddeapi.dll","NDdeTrustedShareEnumW",6,0,0,0xa},
        {"crypt32.dll","CryptSignAndEncryptMessage",8,0,0,0x24},{"crypt32.dll","CryptDecryptAndVerifyMessageSignature",9,0,0,0x14},
        {"ws2_32.dll","WSCUpdateProvider",5,0,0,8},{"ws2_32.dll","WSCWriteNameSpaceOrder",2,0,0,2},
        {"kernel32.dll","SetTimerQueueTimer",6,0,0,0x38},{"kernel32.dll","SetMessageWaitingIndicator",2,0,0,2},{"kernel32.dll","CancelDeviceWakeupRequest",1},
        {"shell32.dll","SHInvokePrinterCommandA",5,0,0,0x12},{"shell32.dll","SHInvokePrinterCommandW",5,0,0,0x12},
        {"netapi32.dll","NetDfsAdd",5,0,0,0x10},{"netapi32.dll","NetDfsRemove",3},{"netapi32.dll","NetDfsEnum",6,0,0,6},{"netapi32.dll","NetDfsGetInfo",5,0,0,8},
        {"netapi32.dll","NetDfsSetInfo",5,0,0,8},{"netapi32.dll","NetDfsMove",3,0,0,4},{"netapi32.dll","NetDfsRename",2},{"netapi32.dll","NetEnumerateTrustedDomains",2},{"netapi32.dll","NetRemoteComputerSupports",3,0,0,2},
        {"setupapi.dll","pSetupStringFromGuid",3,0,0,4},{"setupapi.dll","pSetupGuidFromString",2},{"setupapi.dll","pSetupIsGuidNull",1},{"setupapi.dll","pSetupMakeSurePathExists",1},
        {"setupapi.dll","SetupDiMoveDuplicateDevice",2},{"user32.dll","EndTask",3,0,0,6},{"user32.dll","GetMenuIndex",2},
        {"rpcrt4.dll","RpcMgmtEnableIdleCleanup",0},{"rpcrt4.dll","RpcMgmtSetCancelTimeout",1,0,0,1},{"rpcrt4.dll","RpcMgmtSetServerStackSize",1,0,0,1},{"rpcrt4.dll","RpcMgmtSetAuthorizationFn",1},
        {"rpcrt4.dll","RpcSsDontSerializeContext",0},{"rpcrt4.dll","RpcErrorStartEnumeration",1},{"rpcrt4.dll","RpcErrorGetNextRecord",3,0,0,2},{"rpcrt4.dll","RpcErrorEndEnumeration",1},
        {"rpcrt4.dll","RpcErrorLoadErrorInfo",3,0,0,2},{"rpcrt4.dll","RpcErrorSaveErrorInfo",3},
        {"rpcrt4.dll","RpcErrorAddRecord",1},{"rpcrt4.dll","RpcErrorClearInformation",0},{"rpcrt4.dll","RpcErrorGetNumberOfRecords",2},{"rpcrt4.dll","RpcErrorResetEnumeration",1},
        {"mscoree.dll","ND_RU1",2},{"mscoree.dll","ND_RI2",2},{"mscoree.dll","ND_RI4",2},{"mscoree.dll","ND_RI8",2},{"mscoree.dll","ND_WU1",3},{"mscoree.dll","ND_WI2",3},{"mscoree.dll","ND_WI4",3},
        {"mscoree.dll","ND_WI8",3,4},{"mscoree.dll","ND_CopyObjDst",4},{"mscoree.dll","ND_CopyObjSrc",4},
        {"mscoree.dll","CLRCreateInstance",3},{"mscoree.dll","ClrCreateManagedInstance",3},{"mscoree.dll","CorBindToCurrentRuntime",4},{"mscoree.dll","CorBindToRuntimeEx",6},{"mscoree.dll","CorBindToRuntimeHost",8},
        {"mscoree.dll","GetCORSystemDirectory",3},{"mscoree.dll","GetCORVersion",3},{"mscoree.dll","GetRequestedRuntimeVersion",4},{"mscoree.dll","GetRequestedRuntimeInfo",11},{"mscoree.dll","GetVersionFromProcess",4},
        {"mscoree.dll","LoadLibraryShim",4},{"mscoree.dll","CorExitProcess",1},{"mscoree.dll","CoInitializeCor",1},{"mscoree.dll","CoEEShutDownCOM",0},{"mscoree.dll","_CorImageUnloading",1},
        {"win32u.dll","NtUserAlterWindowStyle",3,0,0,6},{"win32u.dll","NtUserQueryWindow",2,0,0,2},{"win32u.dll","NtUserRegisterTouchPadCapable",1,0,0,1},
        {"win32u.dll","NtUserModifyUserStartupInfoFlags",2,0,0,3},
        {"imagehlp.dll","BindImage",3},{"imagehlp.dll","BindImageEx",5,0,0,1},{"imagehlp.dll","GetImageConfigInformation",2},{"imagehlp.dll","SetImageConfigInformation",2},
        {"cabinet.dll","CreateCompressor",3,0,0,1},{"cabinet.dll","CreateDecompressor",3,0,0,1},{"cabinet.dll","Compress",6},{"cabinet.dll","Decompress",6},{"cabinet.dll","CloseCompressor",1},{"cabinet.dll","CloseDecompressor",1},
        {"cabinet.dll","ResetCompressor",1},{"cabinet.dll","ResetDecompressor",1},{"cabinet.dll","SetCompressorInformation",4,0,0,2},{"cabinet.dll","QueryCompressorInformation",4,0,0,2},
        {"cabinet.dll","SetDecompressorInformation",4,0,0,2},{"cabinet.dll","QueryDecompressorInformation",4,0,0,2},
        {"cabinet.dll","FCICreate",13,0,0,0,true},{"cabinet.dll","FCIAddFile",8,0,0,0x88,true},{"cabinet.dll","FCIFlushFolder",3,0,0,0,true},{"cabinet.dll","FCIFlushCabinet",4,0,0,2,true},{"cabinet.dll","FCIDestroy",1,0,0,0,true},
        {"wow32.dll","WOWGetDescriptor",2},{"wow32.dll","WOWCallback16",2},{"wow32.dll","WOWCallback16Ex",5},{"wow32.dll","WOWDirectedYield16",1},{"wow32.dll","WOWGetVDMPointer",3},{"wow32.dll","WOWGetVDMPointerFix",3},{"wow32.dll","WOWGetVDMPointerUnfix",1},{"wow32.dll","WOWGlobalAlloc16",2},{"wow32.dll","WOWGlobalAllocLock16",3},{"wow32.dll","WOWGlobalFree16",1},{"wow32.dll","WOWGlobalLock16",1},{"wow32.dll","WOWGlobalLockSize16",2},{"wow32.dll","WOWGlobalUnlock16",1},{"wow32.dll","WOWGlobalUnlockFree16",1},{"wow32.dll","WOWHandle16",2},{"wow32.dll","WOWHandle32",2},{"wow32.dll","WOWYield16",0},
        {"shlwapi.dll","StopWatchMode",0},{"shlwapi.dll","StopWatchFlush",0},{"shlwapi.dll","StopWatchA",5},{"shlwapi.dll","StopWatchW",5},{"shlwapi.dll","StopWatch_TimerHandler",4},{"shlwapi.dll","StopWatch_MarkFrameStart",1},{"shlwapi.dll","StopWatch_MarkJavaStop",3},{"shlwapi.dll","StopWatch_SetMsgLastLocation",1},{"shlwapi.dll","SHQueueUserWorkItem",7},{"shlwapi.dll","SHSetTimerQueueTimer",7},{"shlwapi.dll","SHGetMachineInfo",1},{"shlwapi.dll","SHFlushSFCacheWrap",0},
        {"loadperf.dll","LoadPerfCounterTextStringsA",2,0,0,2},{"loadperf.dll","LoadPerfCounterTextStringsW",2,0,0,2},{"loadperf.dll","UnloadPerfCounterTextStringsA",2,0,0,2},{"loadperf.dll","UnloadPerfCounterTextStringsW",2,0,0,2},
        {"loadperf.dll","InstallPerfDllA",3},{"loadperf.dll","InstallPerfDllW",3},{"loadperf.dll","UpdatePerfNameFilesA",4},{"loadperf.dll","UpdatePerfNameFilesW",4},
        {"loadperf.dll","SetServiceAsTrustedA",2},{"loadperf.dll","SetServiceAsTrustedW",2},{"loadperf.dll","BackupPerfRegistryToFileW",2},{"loadperf.dll","RestorePerfRegistryFromFileW",2},{"shell32.dll","SHFlushSFCache",0},
        {"combase.dll","RoFailFastWithErrorContext",1,0,0,1},{"combase.dll","RoFailFastWithErrorContextInternal2",3,0,0,3},
        {"setupapi.dll","SetupDiChangeState",2},{"setupapi.dll","SetupDiUnremoveDevice",2},{"setupapi.dll","SetupDiSelectDevice",2},{"setupapi.dll","SetupDiSelectOEMDrv",3},{"setupapi.dll","SetupDiAskForOEMDisk",2},{"setupapi.dll","SetupSetPlatformPathOverrideA",1},{"setupapi.dll","SetupSetPlatformPathOverrideW",1},{"setupapi.dll","CM_Register_Device_InterfaceA",6},{"setupapi.dll","CM_Register_Device_InterfaceW",6},{"setupapi.dll","CM_Register_Device_Interface_ExA",7},{"setupapi.dll","CM_Register_Device_Interface_ExW",7},{"setupapi.dll","CM_Unregister_Device_InterfaceA",2},{"setupapi.dll","CM_Unregister_Device_InterfaceW",2},{"setupapi.dll","CM_Unregister_Device_Interface_ExA",3},{"setupapi.dll","CM_Unregister_Device_Interface_ExW",3},{"setupapi.dll","CM_Uninstall_DevNode",2},{"setupapi.dll","CM_Uninstall_DevNode_Ex",3},
        {"setupapi.dll","SetupDiGetDeviceInterfaceAlias",4},{"setupapi.dll","SetupDiGetClassImageList",1},{"setupapi.dll","SetupDiGetClassImageListExA",3},{"setupapi.dll","SetupDiGetClassImageListExW",3},{"setupapi.dll","SetupDiGetClassImageIndex",3},{"setupapi.dll","SetupDiDestroyClassImageList",1},{"setupapi.dll","SetupDiGetClassBitmapIndex",2},{"setupapi.dll","SetupDiLoadClassIcon",3},{"setupapi.dll","SetupDiDrawMiniIcon",4,0,0x2,0xc},{"setupapi.dll","SetupDiCancelDriverInfoSearch",1},{"setupapi.dll","SetupDiGetWizardPage",5,0,0,0x18},{"internal-setup-wizard","PageProc",4,0,0,0x2},{"internal-setup-wizard","PageCallback",3,0,0,0x2},{"setupapi.dll","SetupDiGetClassDevPropertySheetsA",6,0,0,0x28},{"setupapi.dll","SetupDiGetClassDevPropertySheetsW",6,0,0,0x28},
        {"setupapi.dll","SetupDiInstallClassExA",7,0,0,4},{"setupapi.dll","SetupDiInstallClassExW",7,0,0,4},
        {"oledlg.dll","OleUIInsertObjectA",1},{"oledlg.dll","OleUIInsertObjectW",1},{"oledlg.dll","OleUIPasteSpecialA",1},{"oledlg.dll","OleUIPasteSpecialW",1},{"oledlg.dll","OleUIEditLinksA",1},{"oledlg.dll","OleUIEditLinksW",1},{"oledlg.dll","OleUIChangeIconA",1},{"oledlg.dll","OleUIChangeIconW",1},{"oledlg.dll","OleUIConvertA",1},{"oledlg.dll","OleUIConvertW",1},{"oledlg.dll","OleUIObjectPropertiesA",1},{"oledlg.dll","OleUIObjectPropertiesW",1},{"oledlg.dll","OleUIChangeSourceA",1},{"oledlg.dll","OleUIChangeSourceW",1},{"oledlg.dll","OleUICanConvertOrActivateAs",3,0,0,6},
        {"msports.dll","ComDBOpen",1},{"msports.dll","ComDBClose",1},{"msports.dll","ComDBGetCurrentPortUsage",5},{"msports.dll","ComDBClaimNextFreePort",2},{"msports.dll","ComDBClaimPort",4},{"msports.dll","ComDBReleasePort",2},{"msports.dll","ComDBResizeDatabase",2},
        {"xolehlp.dll","DtcGetTransactionManager",7,0,0,0x18,true},{"xolehlp.dll","DtcGetTransactionManagerC",7,0,0,0x18,true},{"xolehlp.dll","DtcGetTransactionManagerExA",6,0,0,8,true},{"xolehlp.dll","DtcGetTransactionManagerExW",6,0,0,8,true},
        {"iphlpapi.dll","EnableRouter",2},{"iphlpapi.dll","UnenableRouter",2},{"netapi32.dll","I_BrowserQueryEmulatedDomains",3},{"netapi32.dll","I_BrowserSetNetlogonState",4,0,0,8},
        {"msimg32.dll","vSetDdrawflag",0},{"apphelp.dll","SdbInitDatabase",2,0,0,1},{"apphelp.dll","SetPermLayerState",5,0,0,0x1c},
        {"dnsapi.dll","DnsIsStatusRcode",1,0,0,1},{"dnsapi.dll","DnsMapRcodeToStatus",1,0,0,1},{"dnsapi.dll","DnsRecordStringForType",1,0,0,1},{"dnsapi.dll","DnsRecordStringForWritableType",1,0,0,1},
        {"dnsapi.dll","DnsRecordTypeForName",2,0,0,2},{"dnsapi.dll","DnsNameCompareEx_A",3,0,0,4},{"dnsapi.dll","DnsNameCompareEx_W",3,0,0,4},{"dnsapi.dll","DnsNameCompareEx_UTF8",3,0,0,4},
        {"bluetoothapis.dll","BluetoothRegisterForAuthentication",4},{"bluetoothapis.dll","BluetoothSendAuthenticationResponse",3},{"bluetoothapis.dll","BluetoothUpdateDeviceRecord",1},
        {"bluetoothapis.dll","BluetoothSetServiceState",4,0,0,8},{"bluetoothapis.dll","BluetoothEnumerateInstalledServices",4},{"bluetoothapis.dll","BluetoothIsVersionAvailable",2,0,0,3},
        {"bluetoothapis.dll","BluetoothSetLocalServiceInfo",4,0,0,4},
        {"clusapi.dll","AddClusterResourceDependency",2},{"clusapi.dll","AddClusterResourceNode",2},{"clusapi.dll","BackupClusterDatabase",2},{"clusapi.dll","CanResourceBeDependent",2},{"clusapi.dll","ChangeClusterResourceGroup",2},{"clusapi.dll","CloseClusterGroup",1},
        {"clusapi.dll","CloseClusterNetInterface",1},{"clusapi.dll","CloseClusterNetwork",1},{"clusapi.dll","CloseClusterNode",1},{"clusapi.dll","CloseClusterNotifyPort",1},{"clusapi.dll","CloseClusterResource",1},{"clusapi.dll","ClusterControl",8},
        {"clusapi.dll","ClusterGetEnumCount",1},{"clusapi.dll","ClusterGroupCloseEnum",1},{"clusapi.dll","ClusterGroupControl",8},{"clusapi.dll","ClusterGroupEnum",5},{"clusapi.dll","ClusterGroupGetEnumCount",1},{"clusapi.dll","ClusterGroupOpenEnum",2},
        {"clusapi.dll","ClusterNetInterfaceControl",8},{"clusapi.dll","ClusterNetworkCloseEnum",1},{"clusapi.dll","ClusterNetworkControl",8},{"clusapi.dll","ClusterNetworkEnum",5},{"clusapi.dll","ClusterNetworkGetEnumCount",1},{"clusapi.dll","ClusterNetworkOpenEnum",2},
        {"clusapi.dll","ClusterNodeCloseEnum",1},{"clusapi.dll","ClusterNodeControl",8},{"clusapi.dll","ClusterNodeEnum",5},{"clusapi.dll","ClusterNodeGetEnumCount",1},{"clusapi.dll","ClusterNodeOpenEnum",2},{"clusapi.dll","ClusterRegCloseKey",1},
        {"clusapi.dll","ClusterRegCreateKey",7},{"clusapi.dll","ClusterRegDeleteKey",2},{"clusapi.dll","ClusterRegDeleteValue",2},{"clusapi.dll","ClusterRegEnumKey",5},{"clusapi.dll","ClusterRegEnumValue",7},{"clusapi.dll","ClusterRegGetKeySecurity",4},
        {"clusapi.dll","ClusterRegOpenKey",4},{"clusapi.dll","ClusterRegQueryInfoKey",8},{"clusapi.dll","ClusterRegQueryValue",5},{"clusapi.dll","ClusterRegSetKeySecurity",3},{"clusapi.dll","ClusterRegSetValue",5},{"clusapi.dll","ClusterResourceCloseEnum",1},
        {"clusapi.dll","ClusterResourceControl",8},{"clusapi.dll","ClusterResourceEnum",5},{"clusapi.dll","ClusterResourceGetEnumCount",1},{"clusapi.dll","ClusterResourceOpenEnum",2},{"clusapi.dll","ClusterResourceTypeCloseEnum",1},{"clusapi.dll","ClusterResourceTypeControl",9},
        {"clusapi.dll","ClusterResourceTypeEnum",5},{"clusapi.dll","ClusterResourceTypeGetEnumCount",1},{"clusapi.dll","ClusterResourceTypeOpenEnum",3},{"clusapi.dll","CreateClusterGroup",2},{"clusapi.dll","CreateClusterNotifyPort",4},{"clusapi.dll","CreateClusterResource",4},
        {"clusapi.dll","CreateClusterResourceType",6},{"clusapi.dll","DeleteClusterGroup",1},{"clusapi.dll","DeleteClusterResource",1},{"clusapi.dll","DeleteClusterResourceType",2},{"clusapi.dll","EvictClusterNode",1},{"clusapi.dll","EvictClusterNodeEx",3},
        {"clusapi.dll","FailClusterResource",1},{"clusapi.dll","GetClusterFromGroup",1},{"clusapi.dll","GetClusterFromNetInterface",1},{"clusapi.dll","GetClusterFromNetwork",1},{"clusapi.dll","GetClusterFromNode",1},{"clusapi.dll","GetClusterFromResource",1},
        {"clusapi.dll","GetClusterGroupKey",2},{"clusapi.dll","GetClusterGroupState",3},{"clusapi.dll","GetClusterKey",2},{"clusapi.dll","GetClusterNetInterface",5},{"clusapi.dll","GetClusterNetInterfaceKey",2},{"clusapi.dll","GetClusterNetInterfaceState",1},
        {"clusapi.dll","GetClusterNetworkId",3},{"clusapi.dll","GetClusterNetworkKey",2},{"clusapi.dll","GetClusterNetworkState",1},{"clusapi.dll","GetClusterNodeId",3},{"clusapi.dll","GetClusterNodeKey",2},{"clusapi.dll","GetClusterNodeState",1},
        {"clusapi.dll","GetClusterNotify",6},{"clusapi.dll","GetClusterQuorumResource",6},{"clusapi.dll","GetClusterResourceKey",2},{"clusapi.dll","GetClusterResourceNetworkName",3},{"clusapi.dll","GetClusterResourceState",5},{"clusapi.dll","GetClusterResourceTypeKey",3},
        {"clusapi.dll","MoveClusterGroup",2},{"clusapi.dll","OfflineClusterGroup",1},{"clusapi.dll","OfflineClusterResource",1},{"clusapi.dll","OnlineClusterGroup",2},{"clusapi.dll","OnlineClusterResource",1},{"clusapi.dll","OpenClusterGroup",2},
        {"clusapi.dll","OpenClusterNetInterface",2},{"clusapi.dll","OpenClusterNetwork",2},{"clusapi.dll","OpenClusterNode",2},{"clusapi.dll","OpenClusterResource",2},{"clusapi.dll","PauseClusterNode",1},{"clusapi.dll","RegisterClusterNotify",4},
        {"clusapi.dll","RemoveClusterResourceDependency",2},{"clusapi.dll","RemoveClusterResourceNode",2},{"clusapi.dll","RestoreClusterDatabase",3},{"clusapi.dll","ResumeClusterNode",1},{"clusapi.dll","SetClusterGroupName",2},{"clusapi.dll","SetClusterGroupNodeList",3},
        {"clusapi.dll","SetClusterName",2},{"clusapi.dll","SetClusterNetworkName",2},{"clusapi.dll","SetClusterNetworkPriorityOrder",3},{"clusapi.dll","SetClusterQuorumResource",3},{"clusapi.dll","SetClusterResourceName",2},{"clusapi.dll","SetClusterServiceAccountPassword",5},
        {"fwpuclnt.dll","FwpmCalloutAdd0",4},{"fwpuclnt.dll","FwpmCalloutCreateEnumHandle0",3},{"fwpuclnt.dll","FwpmCalloutDeleteById0",2},{"fwpuclnt.dll","FwpmCalloutDeleteByKey0",2},{"fwpuclnt.dll","FwpmCalloutDestroyEnumHandle0",2},
        {"fwpuclnt.dll","FwpmCalloutEnum0",5},{"fwpuclnt.dll","FwpmCalloutGetById0",3},{"fwpuclnt.dll","FwpmCalloutGetByKey0",3},{"fwpuclnt.dll","FwpmCalloutGetSecurityInfoByKey0",8},{"fwpuclnt.dll","FwpmCalloutSetSecurityInfoByKey0",7},
        {"fwpuclnt.dll","FwpmCalloutSubscribeChanges0",5},{"fwpuclnt.dll","FwpmCalloutSubscriptionsGet0",3},{"fwpuclnt.dll","FwpmCalloutUnsubscribeChanges0",2},{"fwpuclnt.dll","FwpmEngineGetOption0",3},{"fwpuclnt.dll","FwpmEngineGetSecurityInfo0",7},
        {"fwpuclnt.dll","FwpmEngineSetOption0",3},{"fwpuclnt.dll","FwpmEngineSetSecurityInfo0",6},{"fwpuclnt.dll","FwpmFilterDeleteById0",2,0x2},{"fwpuclnt.dll","FwpmFilterDeleteByKey0",2},{"fwpuclnt.dll","FwpmFilterGetById0",3,0x2},
        {"fwpuclnt.dll","FwpmFilterGetByKey0",3},{"fwpuclnt.dll","FwpmFilterGetSecurityInfoByKey0",8},{"fwpuclnt.dll","FwpmFilterSetSecurityInfoByKey0",7},{"fwpuclnt.dll","FwpmFilterSubscribeChanges0",5},{"fwpuclnt.dll","FwpmFilterSubscriptionsGet0",3},
        {"fwpuclnt.dll","FwpmFilterUnsubscribeChanges0",2},{"fwpuclnt.dll","FwpmGetAppIdFromFileName0",2},{"fwpuclnt.dll","FwpmIPsecTunnelDeleteByKey0",2},{"fwpuclnt.dll","FwpmLayerCreateEnumHandle0",3},{"fwpuclnt.dll","FwpmLayerDestroyEnumHandle0",2},
        {"fwpuclnt.dll","FwpmLayerEnum0",5},{"fwpuclnt.dll","FwpmLayerGetById0",3},{"fwpuclnt.dll","FwpmLayerGetByKey0",3},{"fwpuclnt.dll","FwpmLayerGetSecurityInfoByKey0",8},{"fwpuclnt.dll","FwpmLayerSetSecurityInfoByKey0",7},
        {"fwpuclnt.dll","FwpmNetEventCreateEnumHandle0",3},{"fwpuclnt.dll","FwpmNetEventDestroyEnumHandle0",2},{"fwpuclnt.dll","FwpmNetEventEnum0",5},{"fwpuclnt.dll","FwpmNetEventsGetSecurityInfo0",7},{"fwpuclnt.dll","FwpmNetEventsSetSecurityInfo0",6},
        {"fwpuclnt.dll","FwpmProviderAdd0",3},{"fwpuclnt.dll","FwpmProviderContextAdd0",4},{"fwpuclnt.dll","FwpmProviderContextCreateEnumHandle0",3},{"fwpuclnt.dll","FwpmProviderContextDeleteById0",2,0x2},{"fwpuclnt.dll","FwpmProviderContextDeleteByKey0",2},
        {"fwpuclnt.dll","FwpmProviderContextDestroyEnumHandle0",2},{"fwpuclnt.dll","FwpmProviderContextEnum0",5},{"fwpuclnt.dll","FwpmProviderContextGetById0",3,0x2},{"fwpuclnt.dll","FwpmProviderContextGetByKey0",3},{"fwpuclnt.dll","FwpmProviderContextGetSecurityInfoByKey0",8},
        {"fwpuclnt.dll","FwpmProviderContextSetSecurityInfoByKey0",7},{"fwpuclnt.dll","FwpmProviderContextSubscribeChanges0",5},{"fwpuclnt.dll","FwpmProviderContextSubscriptionsGet0",3},{"fwpuclnt.dll","FwpmProviderContextUnsubscribeChanges0",2},{"fwpuclnt.dll","FwpmProviderCreateEnumHandle0",3},
        {"fwpuclnt.dll","FwpmProviderDeleteByKey0",2},{"fwpuclnt.dll","FwpmProviderDestroyEnumHandle0",2},{"fwpuclnt.dll","FwpmProviderEnum0",5},{"fwpuclnt.dll","FwpmProviderGetByKey0",3},{"fwpuclnt.dll","FwpmProviderGetSecurityInfoByKey0",8},
        {"fwpuclnt.dll","FwpmProviderSetSecurityInfoByKey0",7},{"fwpuclnt.dll","FwpmProviderSubscribeChanges0",5},{"fwpuclnt.dll","FwpmProviderSubscriptionsGet0",3},{"fwpuclnt.dll","FwpmProviderUnsubscribeChanges0",2},{"fwpuclnt.dll","FwpmSessionCreateEnumHandle0",3},
        {"fwpuclnt.dll","FwpmSessionDestroyEnumHandle0",2},{"fwpuclnt.dll","FwpmSessionEnum0",5},{"fwpuclnt.dll","FwpmSubLayerCreateEnumHandle0",3},{"fwpuclnt.dll","FwpmSubLayerDeleteByKey0",2},{"fwpuclnt.dll","FwpmSubLayerDestroyEnumHandle0",2},
        {"fwpuclnt.dll","FwpmSubLayerEnum0",5},{"fwpuclnt.dll","FwpmSubLayerGetSecurityInfoByKey0",8},{"fwpuclnt.dll","FwpmSubLayerSubscribeChanges0",5},{"fwpuclnt.dll","FwpmSubLayerSubscriptionsGet0",3},{"fwpuclnt.dll","FwpmSubLayerUnsubscribeChanges0",2},
        {"fwpuclnt.dll","FwpmTransactionAbort0",1},{"fwpuclnt.dll","FwpmTransactionBegin0",2},{"fwpuclnt.dll","FwpmTransactionCommit0",1},{"fwpuclnt.dll","IPsecGetStatistics0",2},{"fwpuclnt.dll","IPsecSaContextAddInbound0",3,0x2},
        {"fwpuclnt.dll","IPsecSaContextAddOutbound0",3,0x2},{"fwpuclnt.dll","IPsecSaContextCreate0",4},{"fwpuclnt.dll","IPsecSaContextCreateEnumHandle0",3},{"fwpuclnt.dll","IPsecSaContextDeleteById0",2,0x2},{"fwpuclnt.dll","IPsecSaContextDestroyEnumHandle0",2},
        {"fwpuclnt.dll","IPsecSaContextEnum0",5},{"fwpuclnt.dll","IPsecSaContextExpire0",2,0x2},{"fwpuclnt.dll","IPsecSaContextGetById0",3,0x2},{"fwpuclnt.dll","IPsecSaContextGetSpi0",4,0x2},{"fwpuclnt.dll","IPsecSaCreateEnumHandle0",3},
        {"fwpuclnt.dll","IPsecSaDbGetSecurityInfo0",7},{"fwpuclnt.dll","IPsecSaDbSetSecurityInfo0",6},{"fwpuclnt.dll","IPsecSaDestroyEnumHandle0",2},{"fwpuclnt.dll","IPsecSaEnum0",5},{"fwpuclnt.dll","IkeextGetStatistics0",2},
        {"fwpuclnt.dll","IkeextSaCreateEnumHandle0",3},{"fwpuclnt.dll","IkeextSaDbGetSecurityInfo0",7},{"fwpuclnt.dll","IkeextSaDbSetSecurityInfo0",6},{"fwpuclnt.dll","IkeextSaDeleteById0",2,0x2},{"fwpuclnt.dll","IkeextSaDestroyEnumHandle0",2},
        {"fwpuclnt.dll","IkeextSaEnum0",5},{"fwpuclnt.dll","IkeextSaGetById0",3,0x2},{"mprapi.dll","MprAdminBufferFree",1},{"mprapi.dll","MprAdminConnectionClearStats",2},{"mprapi.dll","MprAdminConnectionEnum",7},
        {"mprapi.dll","MprAdminConnectionGetInfo",4},{"mprapi.dll","MprAdminDeregisterConnectionNotification",2},{"mprapi.dll","MprAdminDeviceEnum",4},{"mprapi.dll","MprAdminInterfaceConnect",4},{"mprapi.dll","MprAdminInterfaceCreate",4},
        {"mprapi.dll","MprAdminInterfaceDelete",2},{"mprapi.dll","MprAdminInterfaceDeviceGetInfo",5},{"mprapi.dll","MprAdminInterfaceDeviceSetInfo",5},{"mprapi.dll","MprAdminInterfaceDisconnect",2},{"mprapi.dll","MprAdminInterfaceEnum",7},
        {"mprapi.dll","MprAdminInterfaceGetCredentialsEx",4},{"mprapi.dll","MprAdminInterfaceGetHandle",4},{"mprapi.dll","MprAdminInterfaceGetInfo",4},{"mprapi.dll","MprAdminInterfaceQueryUpdateResult",4},{"mprapi.dll","MprAdminInterfaceSetCredentialsEx",4},
        {"mprapi.dll","MprAdminInterfaceSetInfo",4},{"mprapi.dll","MprAdminInterfaceTransportAdd",5},{"mprapi.dll","MprAdminInterfaceTransportGetInfo",5},{"mprapi.dll","MprAdminInterfaceTransportRemove",3},{"mprapi.dll","MprAdminInterfaceTransportSetInfo",5},
        {"mprapi.dll","MprAdminInterfaceUpdatePhonebookInfo",2},{"mprapi.dll","MprAdminInterfaceUpdateRoutes",4},{"mprapi.dll","MprAdminMIBBufferFree",1},{"mprapi.dll","MprAdminMIBEntryCreate",5},{"mprapi.dll","MprAdminMIBEntryDelete",5},
        {"mprapi.dll","MprAdminMIBEntryGet",7},{"mprapi.dll","MprAdminMIBEntryGetFirst",7},{"mprapi.dll","MprAdminMIBEntryGetNext",7},{"mprapi.dll","MprAdminMIBEntrySet",5},{"mprapi.dll","MprAdminMIBServerConnect",2},
        {"mprapi.dll","MprAdminMIBServerDisconnect",1},{"mprapi.dll","MprAdminPortClearStats",2},{"mprapi.dll","MprAdminPortDisconnect",2},{"mprapi.dll","MprAdminPortEnum",8},{"mprapi.dll","MprAdminPortGetInfo",4},
        {"mprapi.dll","MprAdminPortReset",2},{"mprapi.dll","MprAdminRegisterConnectionNotification",2},{"mprapi.dll","MprAdminSendUserMessage",3},{"mprapi.dll","MprAdminServerConnect",2},{"mprapi.dll","MprAdminServerDisconnect",1},
        {"mprapi.dll","MprAdminEstablishDomainRasServer",3,0,0,0x4},{"mprapi.dll","MprAdminIsDomainRasServer",3},{"mprapi.dll","MprAdminGetPDCServer",3},
        {"mprapi.dll","MprAdminInterfaceGetCredentials",5},{"mprapi.dll","MprAdminInterfaceSetCredentials",5},
        {"mprapi.dll","MprAdminUserGetInfo",4,0,0,0x4},{"mprapi.dll","MprAdminUserSetInfo",4,0,0,0x4},{"mprapi.dll","RasAdminUserGetInfo",3},{"mprapi.dll","RasAdminUserSetInfo",3},
        {"mprapi.dll","MprConfigServerInstall",2,0,0,0x1},{"mprapi.dll","MprSetupIpInIpInterfaceFriendlyNameCreate",2},{"mprapi.dll","MprSetupIpInIpInterfaceFriendlyNameDelete",2},
        {"mprapi.dll","MprSetupIpInIpInterfaceFriendlyNameEnum",3},{"mprapi.dll","MprSetupIpInIpInterfaceFriendlyNameFree",1},
        {"mprapi.dll","MprAdminServerGetCredentials",3},{"mprapi.dll","MprAdminServerGetInfo",3},{"mprapi.dll","MprAdminServerSetCredentials",3},{"mprapi.dll","MprAdminTransportCreate",8},{"mprapi.dll","MprAdminTransportGetInfo",6},
        {"mprapi.dll","MprAdminTransportSetInfo",6},{"mprapi.dll","MprConfigBufferFree",1},{"mprapi.dll","MprConfigGetFriendlyName",4},{"mprapi.dll","MprConfigGetGuidName",4},{"mprapi.dll","MprConfigInterfaceCreate",4},
        {"mprapi.dll","MprConfigInterfaceDelete",2},{"mprapi.dll","MprConfigInterfaceEnum",7},{"mprapi.dll","MprConfigInterfaceGetHandle",3},{"mprapi.dll","MprConfigInterfaceGetInfo",5},{"mprapi.dll","MprConfigInterfaceSetInfo",4},
        {"mprapi.dll","MprConfigInterfaceTransportAdd",7},{"mprapi.dll","MprConfigInterfaceTransportEnum",8},{"mprapi.dll","MprConfigInterfaceTransportGetHandle",4},{"mprapi.dll","MprConfigInterfaceTransportGetInfo",5},{"mprapi.dll","MprConfigInterfaceTransportRemove",3},
        {"mprapi.dll","MprConfigInterfaceTransportSetInfo",5},{"mprapi.dll","MprConfigServerBackup",2},{"mprapi.dll","MprConfigServerDisconnect",1},{"mprapi.dll","MprConfigServerGetInfo",3},{"mprapi.dll","MprConfigServerRefresh",1},
        {"mprapi.dll","MprConfigServerRestore",2},{"mprapi.dll","MprConfigTransportCreate",9},{"mprapi.dll","MprConfigTransportDelete",2},{"mprapi.dll","MprConfigTransportEnum",7},{"mprapi.dll","MprConfigTransportGetHandle",3},
        {"mprapi.dll","MprConfigTransportGetInfo",7},{"mprapi.dll","MprConfigTransportSetInfo",7},
        {"mprapi.dll","MprInfoCreate",2},{"mprapi.dll","MprInfoDelete",1},{"mprapi.dll","MprInfoRemoveAll",2},{"mprapi.dll","MprInfoDuplicate",2},{"mprapi.dll","MprInfoBlockAdd",6},{"mprapi.dll","MprInfoBlockRemove",3},{"mprapi.dll","MprInfoBlockSet",6},{"mprapi.dll","MprInfoBlockFind",5},{"mprapi.dll","MprInfoBlockQuerySize",1},
        {"traffic.dll","TcAddFilter",3},{"traffic.dll","TcAddFlow",5},{"traffic.dll","TcCloseInterface",1},{"traffic.dll","TcDeleteFilter",1},{"traffic.dll","TcDeleteFlow",1},{"traffic.dll","TcEnumerateFlows",5},
        {"traffic.dll","TcEnumerateInterfaces",3},{"traffic.dll","TcGetFlowNameA",3},{"traffic.dll","TcGetFlowNameW",3},{"traffic.dll","TcModifyFlow",2},{"traffic.dll","TcOpenInterfaceA",4},{"traffic.dll","TcOpenInterfaceW",4},
        {"traffic.dll","TcQueryFlowA",4},{"traffic.dll","TcQueryFlowW",4},{"traffic.dll","TcQueryInterface",5},{"traffic.dll","TcSetFlowA",4},{"traffic.dll","TcSetFlowW",4},{"traffic.dll","TcSetInterface",4},
        {"virtdisk.dll","AddVirtualDiskParent",2},{"virtdisk.dll","AttachVirtualDisk",6},{"virtdisk.dll","BreakMirrorVirtualDisk",1},{"virtdisk.dll","CompactVirtualDisk",4},{"virtdisk.dll","CreateVirtualDisk",9},{"virtdisk.dll","DeleteVirtualDiskMetadata",2},
        {"virtdisk.dll","EnumerateVirtualDiskMetadata",3},{"virtdisk.dll","ExpandVirtualDisk",4},{"virtdisk.dll","GetVirtualDiskInformation",4},{"virtdisk.dll","GetVirtualDiskMetadata",4},{"virtdisk.dll","GetVirtualDiskOperationProgress",3},{"virtdisk.dll","GetVirtualDiskPhysicalPath",3},
        {"virtdisk.dll","MergeVirtualDisk",4},{"virtdisk.dll","MirrorVirtualDisk",4},{"virtdisk.dll","ResizeVirtualDisk",4},{"virtdisk.dll","SetVirtualDiskInformation",2},{"virtdisk.dll","SetVirtualDiskMetadata",4},
        {"fltlib.dll","FilterAttach",5},{"fltlib.dll","FilterAttachAtAltitude",6},{"fltlib.dll","FilterClose",1},{"fltlib.dll","FilterCreate",2},{"fltlib.dll","FilterDetach",3},{"fltlib.dll","FilterFindNext",5},
        {"fltlib.dll","FilterGetDosName",3},{"fltlib.dll","FilterGetInformation",5},{"fltlib.dll","FilterGetMessage",4},{"fltlib.dll","FilterInstanceClose",1},{"fltlib.dll","FilterInstanceCreate",4},{"fltlib.dll","FilterInstanceFindClose",1},
        {"fltlib.dll","FilterInstanceFindFirst",6},{"fltlib.dll","FilterInstanceFindNext",5},{"fltlib.dll","FilterInstanceGetInformation",5},{"fltlib.dll","FilterReplyMessage",3},{"fltlib.dll","FilterSendMessage",6},{"fltlib.dll","FilterVolumeFindClose",1},
        {"fltlib.dll","FilterVolumeFindFirst",5},{"fltlib.dll","FilterVolumeFindNext",5},{"fltlib.dll","FilterVolumeInstanceFindClose",1},{"fltlib.dll","FilterVolumeInstanceFindFirst",6},{"fltlib.dll","FilterVolumeInstanceFindNext",5},{"ktmw32.dll","CommitComplete",2},
        {"ktmw32.dll","CommitEnlistment",2},{"ktmw32.dll","CreateEnlistment",6},{"ktmw32.dll","CreateResourceManager",5},{"ktmw32.dll","CreateTransactionManager",4},{"ktmw32.dll","GetCurrentClockTransactionManager",2},{"ktmw32.dll","GetEnlistmentId",2},
        {"ktmw32.dll","GetEnlistmentRecoveryInformation",4},{"ktmw32.dll","GetNotificationResourceManager",5},{"ktmw32.dll","GetNotificationResourceManagerAsync",5},{"ktmw32.dll","GetTransactionManagerId",2},{"ktmw32.dll","OpenEnlistment",3},{"ktmw32.dll","OpenResourceManager",3},
        {"ktmw32.dll","OpenTransactionManager",3},{"ktmw32.dll","OpenTransactionManagerById",3},{"ktmw32.dll","PrePrepareComplete",2},{"ktmw32.dll","PrePrepareEnlistment",2},{"ktmw32.dll","PrepareComplete",2},{"ktmw32.dll","PrepareEnlistment",2},
        {"ktmw32.dll","ReadOnlyEnlistment",2},{"ktmw32.dll","RecoverEnlistment",2},{"ktmw32.dll","RecoverResourceManager",1},{"ktmw32.dll","RecoverTransactionManager",1},{"ktmw32.dll","RenameTransactionManager",2},{"ktmw32.dll","RollbackComplete",2},
        {"ktmw32.dll","RollbackEnlistment",2},{"ktmw32.dll","RollforwardTransactionManager",2},{"ktmw32.dll","SetEnlistmentRecoveryInformation",3},{"ktmw32.dll","SetResourceManagerCompletionPort",3},{"ktmw32.dll","SinglePhaseReject",2},
        {"ntdsapi.dll","DsAddSidHistoryA",8},{"ntdsapi.dll","DsAddSidHistoryW",8},{"ntdsapi.dll","DsBindWithCredA",4},{"ntdsapi.dll","DsBindWithCredW",4},{"ntdsapi.dll","DsBindWithSpnA",5},
        {"ntdsapi.dll","DsBindWithSpnW",5},{"ntdsapi.dll","DsFreeDomainControllerInfoA",3},{"ntdsapi.dll","DsFreeDomainControllerInfoW",3},{"ntdsapi.dll","DsFreeNameResultA",1},{"ntdsapi.dll","DsFreeNameResultW",1},
        {"ntdsapi.dll","DsFreeSchemaGuidMapA",1},{"ntdsapi.dll","DsFreeSchemaGuidMapW",1},{"ntdsapi.dll","DsGetDomainControllerInfoA",5},{"ntdsapi.dll","DsGetDomainControllerInfoW",5},{"ntdsapi.dll","DsInheritSecurityIdentityA",4},
        {"ntdsapi.dll","DsInheritSecurityIdentityW",4},{"ntdsapi.dll","DsListDomainsInSiteA",3},{"ntdsapi.dll","DsListDomainsInSiteW",3},{"ntdsapi.dll","DsListInfoForServerA",3},{"ntdsapi.dll","DsListInfoForServerW",3},
        {"ntdsapi.dll","DsListRolesA",2},{"ntdsapi.dll","DsListRolesW",2},{"ntdsapi.dll","DsListServersForDomainInSiteA",4},{"ntdsapi.dll","DsListServersForDomainInSiteW",4},{"ntdsapi.dll","DsListServersInSiteA",3},
        {"ntdsapi.dll","DsListServersInSiteW",3},{"ntdsapi.dll","DsListSitesA",2},{"ntdsapi.dll","DsListSitesW",2},{"ntdsapi.dll","DsMapSchemaGuidsA",4},{"ntdsapi.dll","DsMapSchemaGuidsW",4},
        {"ntdsapi.dll","DsRemoveDsDomainA",2},{"ntdsapi.dll","DsRemoveDsDomainW",2},{"ntdsapi.dll","DsRemoveDsServerA",5},{"ntdsapi.dll","DsRemoveDsServerW",5},{"ntdsapi.dll","DsReplicaAddA",7},
        {"ntdsapi.dll","DsReplicaAddW",7},{"ntdsapi.dll","DsReplicaConsistencyCheck",3},{"ntdsapi.dll","DsReplicaDelA",4},{"ntdsapi.dll","DsReplicaDelW",4},{"ntdsapi.dll","DsReplicaFreeInfo",2},
        {"ntdsapi.dll","DsReplicaGetInfo2W",9},{"ntdsapi.dll","DsReplicaGetInfoW",5},{"ntdsapi.dll","DsReplicaModifyA",9},{"ntdsapi.dll","DsReplicaModifyW",9},{"ntdsapi.dll","DsReplicaSyncA",4},
        {"ntdsapi.dll","DsReplicaSyncAllA",7},{"ntdsapi.dll","DsReplicaSyncAllW",7},{"ntdsapi.dll","DsReplicaSyncW",4},{"ntdsapi.dll","DsReplicaUpdateRefsA",5},{"ntdsapi.dll","DsReplicaUpdateRefsW",5},
        {"ntdsapi.dll","DsReplicaVerifyObjectsA",4},{"ntdsapi.dll","DsReplicaVerifyObjectsW",4},{"ntdsapi.dll","DsUnBindA",1},{"ntdsapi.dll","DsUnBindW",1},{"ntdsapi.dll","DsWriteAccountSpnA",5},
        {"ntdsapi.dll","DsWriteAccountSpnW",5},
        {"rtutils.dll","LogErrorA",4},{"rtutils.dll","LogErrorW",4},{"rtutils.dll","LogEventA",4},{"rtutils.dll","LogEventW",4},{"rtutils.dll","MprSetupProtocolEnum",3},
        {"rtutils.dll","MprSetupProtocolFree",1},{"rtutils.dll","RouterAssert",4},{"rtutils.dll","RouterGetErrorStringA",2},{"rtutils.dll","RouterGetErrorStringW",2},{"rtutils.dll","RouterLogDeregisterA",1},
        {"rtutils.dll","RouterLogDeregisterW",1},{"rtutils.dll","RouterLogEventA",6},{"rtutils.dll","RouterLogEventDataA",7},{"rtutils.dll","RouterLogEventDataW",7},{"rtutils.dll","RouterLogEventExA",6,0,0,0,true},
        {"rtutils.dll","RouterLogEventExW",6,0,0,0,true},{"rtutils.dll","RouterLogEventStringA",7},{"rtutils.dll","RouterLogEventStringW",7},{"rtutils.dll","RouterLogEventValistExA",6},{"rtutils.dll","RouterLogEventValistExW",6},
        {"rtutils.dll","RouterLogEventW",6},{"rtutils.dll","RouterLogRegisterA",1},{"rtutils.dll","RouterLogRegisterW",1},{"rtutils.dll","TraceDeregisterA",1},{"rtutils.dll","TraceDeregisterExA",2},
        {"rtutils.dll","TraceDeregisterExW",2},{"rtutils.dll","TraceDeregisterW",1},{"rtutils.dll","TraceDumpExA",7},{"rtutils.dll","TraceDumpExW",7},{"rtutils.dll","TraceGetConsoleA",2},
        {"rtutils.dll","TraceGetConsoleW",2},{"rtutils.dll","TracePrintfA",3,0,0,0,true},{"rtutils.dll","TracePrintfExA",4,0,0,0,true},{"rtutils.dll","TracePrintfExW",4,0,0,0,true},{"rtutils.dll","TracePrintfW",3,0,0,0,true},
        {"rtutils.dll","TracePutsExA",3},{"rtutils.dll","TracePutsExW",3},{"rtutils.dll","TraceRegisterExA",2},{"rtutils.dll","TraceRegisterExW",2},{"rtutils.dll","TraceVprintfExA",4},
        {"rtutils.dll","TraceVprintfExW",4},
        {"rtutils.dll","CreateWaitEvent",10},{"rtutils.dll","CreateWaitEventBinding",5},{"rtutils.dll","CreateWaitTimer",4},{"rtutils.dll","RegisterWaitEventBinding",1},
        {"rtutils.dll","RegisterWaitEventsTimers",2},{"rtutils.dll","DeRegisterWaitEventBinding",1},{"rtutils.dll","DeRegisterWaitEventBindingSelf",1},
        {"rtutils.dll","DeRegisterWaitEventsTimers",2},{"rtutils.dll","DeRegisterWaitEventsTimersSelf",2},{"rtutils.dll","UpdateWaitTimer",2},
        {"rtutils.dll","WTFreeEvent",1},{"rtutils.dll","WTFreeTimer",1},{"rtutils.dll","DebugPrintWaitWorkerThreads",1},{"rtutils.dll","QueueWorkItem",3},
        {"rtutils.dll","SetIoCompletionProc",2},{"internal-rtutils-wait","EventSignaled",2},{"internal-rtutils-wait","TimerFired",2},
        {"oledlg.dll","OleUIUpdateLinksA",4},{"oledlg.dll","OleUIUpdateLinksW",4},
        {"cabinet.dll","FDICreate",9,0,0,0x80,true},{"cabinet.dll","FDIIsCabinet",3,0,0,0,true},{"cabinet.dll","FDICopy",7,0,0,8,true},{"cabinet.dll","FDIDestroy",1,0,0,0,true},{"cabinet.dll","FDITruncateCabinet",3,0,0,0x4,true},
        {"amsi.dll","AmsiInitialize",2},{"amsi.dll","AmsiUninitialize",1},{"amsi.dll","AmsiOpenSession",2},{"amsi.dll","AmsiCloseSession",2},{"amsi.dll","AmsiScanBuffer",6,0,0,4},
        {"amsi.dll","AmsiScanString",5},{"amsi.dll","DllGetClassObject",3},{"amsi.dll","DllCanUnloadNow",0},{"amsi.dll","DllRegisterServer",0},{"amsi.dll","DllUnregisterServer",0},
        {"sfc.dll","SfcIsFileProtected",2},{"sfc.dll","SfcIsKeyProtected",3},{"sfc.dll","SfcGetNextProtectedFile",2},{"sfc.dll","SRSetRestorePointA",2},{"sfc.dll","SRSetRestorePointW",2},{"sfc_os.dll","SfcIsFileProtected",2},{"sfc_os.dll","SfcIsKeyProtected",3},{"sfc_os.dll","SfcGetNextProtectedFile",2},{"sfc_os.dll","SRSetRestorePointA",2},{"sfc_os.dll","SRSetRestorePointW",2},{"sfc.dll","SRSetRestorePoint",2},{"sfc.dll","SfpVerifyFile",3,0,0,4},{"sfc_os.dll","SfpVerifyFile",3,0,0,4},
        {"srclient.dll","SRSetRestorePointA",2},{"srclient.dll","SRSetRestorePointW",2},{"srclient.dll","SRRemoveRestorePoint",1,0,0,1},
        {"vdmdbg.dll","VDMEnumProcessWOW",2},{"vdmdbg.dll","VDMEnumTaskWOW",3,0,0,1},{"vdmdbg.dll","VDMEnumTaskWOWEx",3,0,0,1},{"vdmdbg.dll","VDMDetectWOW",0},
        {"vdmdbg.dll","VDMKillWOW",0},{"vdmdbg.dll","VDMStartTaskInWOW",3,0,0,5},{"vdmdbg.dll","VDMTerminateTaskWOW",2,0,0,3},{"vdmdbg.dll","VDMProcessException",1},
        {"wintypes.dll","RoIsApiContractMajorVersionPresent",3,0,0,2},{"wintypes.dll","RoIsApiContractPresent",4,0,0,6},{"davclnt.dll","DavRegisterAuthCallback",2,0,0,2},{"davclnt.dll","DavUnregisterAuthCallback",1,0,0,1},
        {"davclnt.dll","NPAddConnection3",5,0,0,0x10},{"davclnt.dll","NPAddConnection",3},{"davclnt.dll","NPCancelConnection",2,0,0,0x2},{"davclnt.dll","NPCloseEnum",1},
        {"davclnt.dll","NPEnumResource",4},{"davclnt.dll","NPFormatNetworkName",5,0,0,0x18},{"davclnt.dll","NPGetCaps",1,0,0,0x1},{"davclnt.dll","NPGetConnection",3},
        {"davclnt.dll","NPGetResourceInformation",4},{"davclnt.dll","NPGetResourceParent",3},{"davclnt.dll","NPGetUniversalName",4,0,0,0x2},{"davclnt.dll","NPGetUser",3},
        {"davclnt.dll","NPOpenEnum",5,0,0,0x7},{"davclnt.dll","DavCancelConnectionsToServer",2,0,0,0x2},{"davclnt.dll","DavGetTheLockOwnerOfTheFile",3},{"davclnt.dll","DavInvalidateCache",1},
        {"vssapi.dll","IsVolumeSnapshotted",3},{"vssapi.dll","IsVolumeSnapshottedInternal",3},{"vssapi.dll","ShouldBlockRevert",2},{"vssapi.dll","ShouldBlockRevertInternal",2},
        {"vssapi.dll","VssFreeSnapshotProperties",1},{"vssapi.dll","VssFreeSnapshotPropertiesInternal",1},
        {"vssapi.dll","GetProviderMgmtInterface",3,0,0x3},{"vssapi.dll","GetProviderMgmtInterfaceInternal",3,0,0x3},{"wofutil.dll","WofIsExternalFile",5},{"wofutil.dll","WofShouldCompressBinaries",2},{"mpr.dll","WNetConnectionDialog",2,0,0,2},
        {"applejuice-pcap-host.dll","ReadCapturePacket",5,0,0,8,true},
        {"applejuice-pcap-host.dll","CloseCaptureFile",1,0,0,0,true},
        {"applejuice-speech-host.dll","SpeechVoiceList",2,0,0,2,true},
        {"applejuice-speech-host.dll","SpeechBegin",7,0,0,0x7a,true},
        {"applejuice-speech-host.dll","SpeechStatus",2,0,0,1,true},
        {"applejuice-speech-host.dll","SpeechRead",4,0,0,0xb,true},
        {"applejuice-speech-host.dll","SpeechEnd",1,0,0,1,true},
        {"applejuice-sqlite.dll","FormatSqlField",4,0,0,0xc},
        {"applejuice-sqlite.dll","QuerySqlLibrary",5,0,0,0x13},
        {"applejuice-sqlite.dll","RandomSqlBytes",2,0,0,1},
        {"applejuice-sqlite.dll","DatabaseCall",3},
        {"applejuice-sqlite.dll","HeapCall",1},
        {"wldap32.dll","ldap_init",2,0,0,0,true},
        {"wldap32.dll","ldap_initA",2,0,0,0,true},
        {"wldap32.dll","ldap_initW",2,0,0,0,true},
        {"wldap32.dll","ldap_set_option",3,0,0,0,true},
        {"wldap32.dll","ldap_set_optionA",3,0,0,0,true},
        {"wldap32.dll","ldap_set_optionW",3,0,0,0,true},
        {"wldap32.dll","ldap_get_option",3,0,0,0,true},
        {"wldap32.dll","ldap_get_optionA",3,0,0,0,true},
        {"wldap32.dll","ldap_get_optionW",3,0,0,0,true},
        {"wldap32.dll","ldap_err2string",1,0,0,0,true},
        {"wldap32.dll","ldap_err2stringA",1,0,0,0,true},
        {"wldap32.dll","ldap_err2stringW",1,0,0,0,true},
        {"wldap32.dll","ldap_get_dn",2,0,0,0,true},
        {"wldap32.dll","ldap_get_dnA",2,0,0,0,true},
        {"wldap32.dll","ldap_get_dnW",2,0,0,0,true},
        {"wldap32.dll","ldap_first_attribute",3,0,0,0,true},
        {"wldap32.dll","ldap_first_attributeA",3,0,0,0,true},
        {"wldap32.dll","ldap_first_attributeW",3,0,0,0,true},
        {"wldap32.dll","ldap_next_attribute",3,0,0,0,true},
        {"wldap32.dll","ldap_next_attributeA",3,0,0,0,true},
        {"wldap32.dll","ldap_next_attributeW",3,0,0,0,true},
        {"wldap32.dll","ldap_get_values_len",3,0,0,0,true},
        {"wldap32.dll","ldap_get_values_lenA",3,0,0,0,true},
        {"wldap32.dll","ldap_get_values_lenW",3,0,0,0,true},
        {"wldap32.dll","ldap_memfree",1,0,0,0,true},
        {"wldap32.dll","ldap_memfreeA",1,0,0,0,true},
        {"wldap32.dll","ldap_memfreeW",1,0,0,0,true},
        {"wldap32.dll","ldap_search_s",7,0,0,0,true},
        {"wldap32.dll","ldap_search_sA",7,0,0,0,true},
        {"wldap32.dll","ldap_search_sW",7,0,0,0,true},
        {"wldap32.dll","ldap_bind_s",4,0,0,0x8,true},
        {"wldap32.dll","ldap_bind_sA",4,0,0,0x8,true},
        {"wldap32.dll","ldap_bind_sW",4,0,0,0x8,true},
        {"wldap32.dll","#45",4,0,0,0x8,true},
        {"wldap32.dll","#72",4,0,0,0x8,true},
        {"wldap32.dll","#73",4,0,0,0x8,true},
        {"wldap32.dll","ldap_simple_bind_s",3,0,0,0,true},
        {"wldap32.dll","ldap_simple_bind_sA",3,0,0,0,true},
        {"wldap32.dll","ldap_simple_bind_sW",3,0,0,0,true},
        {"wldap32.dll","ldap_first_entry",2,0,0,0,true},
        {"wldap32.dll","ldap_next_entry",2,0,0,0,true},
        {"wldap32.dll","ldap_count_entries",2,0,0,0,true},
        {"wldap32.dll","ldap_count_values_len",1,0,0,0,true},
        {"wldap32.dll","ldap_msgfree",1,0,0,0,true},
        {"wldap32.dll","ldap_unbind_s",1,0,0,0,true},
        {"wldap32.dll","ldap_unbind",1,0,0,0,true},
        {"wldap32.dll","ldap_value_free_len",1,0,0,0,true},
        {"wldap32.dll","ber_free",2,0,0,0,true},
        {"wldap32.dll","LdapGetLastError",0,0,0,0,true},
        {"wldap32.dll","#143",2,0,0,0,true},
        {"wldap32.dll","#200",1,0,0,0,true},
        {"wldap32.dll","#211",3,0,0,0,true},
        {"wldap32.dll","#22",1,0,0,0,true},
        {"wldap32.dll","#26",2,0,0,0,true},
        {"wldap32.dll","#27",2,0,0,0,true},
        {"wldap32.dll","#30",2,0,0,0,true},
        {"wldap32.dll","#301",2,0,0,0,true},
        {"wldap32.dll","#32",3,0,0,0,true},
        {"wldap32.dll","#33",3,0,0,0,true},
        {"wldap32.dll","#35",3,0,0,0,true},
        {"wldap32.dll","#41",1,0,0,0,true},
        {"wldap32.dll","#46",1,0,0,0,true},
        {"wldap32.dll","#50",7,0,0,0,true},
        {"wldap32.dll","#60",3,0,0,0,true},
        {"wldap32.dll","#79",1,0,0,0,true},
#include "ldap_extended_descriptors.inc"

        {"x3daudio1_0.dll","X3DAudioInitialize",3},
        {"x3daudio1_0.dll","X3DAudioCalculate",5},
        {"x3daudio1_7.dll","X3DAudioInitialize",3,0,0,0,true},
        {"x3daudio1_7.dll","X3DAudioCalculate",5,0,0,0,true},
        {"bthprops.cpl","BluetoothSdpGetElementData",3},
        {"bthprops.cpl","BluetoothSdpGetContainerElementData",4},
        {"bthprops.cpl","BluetoothSdpGetAttributeValue",4},
        {"bthprops.cpl","BluetoothSdpEnumAttributes",4,0,0,2},
        {"bthprops.cpl","BluetoothSdpGetString",6,0,0,10},
        {"bluetoothapis.dll","BluetoothSdpGetElementData",3},
        {"bluetoothapis.dll","BluetoothSdpGetContainerElementData",4},
        {"bluetoothapis.dll","BluetoothSdpGetAttributeValue",4},
        {"bluetoothapis.dll","BluetoothSdpEnumAttributes",4,0,0,2},
        {"bluetoothapis.dll","BluetoothSdpGetString",6,0,0,10},
#include "bluetooth_descriptors.inc"

        {"setupapi.dll","SetupDiGetClassDevsA",4,0,0,8},
        {"setupapi.dll","SetupDiGetClassDevsW",4,0,0,8},
        {"setupapi.dll","SetupDiGetClassDevsExA",7,0,0,8},
        {"setupapi.dll","SetupDiGetClassDevsExW",7,0,0,8},
        {"setupapi.dll","SetupDiCreateDeviceInfoList",2},
        {"setupapi.dll","SetupDiCreateDeviceInfoListExA",4},{"setupapi.dll","SetupDiCreateDeviceInfoListExW",4},
        {"setupapi.dll","SetupDiGetDeviceInfoListClass",2},
        {"setupapi.dll","SetupDiGetDeviceInfoListDetailA",2},{"setupapi.dll","SetupDiGetDeviceInfoListDetailW",2},
        {"setupapi.dll","SetupDiBuildDriverInfoList",3,0,0,4},{"setupapi.dll","SetupDiDestroyDriverInfoList",3,0,0,4},
        {"setupapi.dll","SetupDiSetSelectedDevice",2},{"setupapi.dll","SetupDiGetSelectedDevice",2},{"setupapi.dll","SetupDiSelectBestCompatDrv",2},
        {"setupapi.dll","SetupDiGetDriverInstallParamsA",4},{"setupapi.dll","SetupDiGetDriverInstallParamsW",4},{"setupapi.dll","SetupDiSetDriverInstallParamsA",4},{"setupapi.dll","SetupDiSetDriverInstallParamsW",4},
        {"setupapi.dll","SetupDiSetSelectedDriverA",3},{"setupapi.dll","SetupDiSetSelectedDriverW",3},{"setupapi.dll","SetupDiGetSelectedDriverA",3},{"setupapi.dll","SetupDiGetSelectedDriverW",3},
        {"setupapi.dll","SetupDiEnumDriverInfoA",5,0,0,12},{"setupapi.dll","SetupDiEnumDriverInfoW",5,0,0,12},
        {"setupapi.dll","SetupGetInfDriverStoreLocationA",6,0,0,16},{"setupapi.dll","SetupGetInfDriverStoreLocationW",6,0,0,16},
        {"setupapi.dll","SetupDiDestroyDeviceInfoList",1},
        {"setupapi.dll","SetupDiEnumDeviceInfo",3,0,0,2},
        {"setupapi.dll","SetupDiDeleteDeviceInfo",2},
        {"setupapi.dll","SetupDiGetDeviceRegistryPropertyA",7,0,0,36},
        {"setupapi.dll","SetupDiGetDeviceRegistryPropertyW",7,0,0,36},
        {"setupapi.dll","SetupDiGetDeviceInstanceIdA",5,0,0,8},
        {"setupapi.dll","SetupDiGetDeviceInstanceIdW",5,0,0,8},
        {"setupapi.dll","SetupDiEnumDeviceInterfaces",5,0,0,8},
        {"setupapi.dll","SetupDiOpenDevRegKey",6,0,0,60},
        {"setupapi.dll","SetupDiOpenDeviceInfoA",5,0,0,8},
        {"setupapi.dll","SetupDiOpenDeviceInfoW",5,0,0,8},
        {"setupapi.dll","SetupDiGetDevicePropertyW",8,0,0,160},{"setupapi.dll","SetupDiSetDevicePropertyW",7,0,0,0x68},{"setupapi.dll","SetupDiDeleteDevRegKey",5,0,0,0x1c},
        {"cfgmgr32.dll","CM_Set_DevNode_PropertyW",6,0,0,0x35},{"cfgmgr32.dll","CM_Set_DevNode_Property_ExW",7,0,0,0x35},
        {"setupapi.dll","SetupDiOpenDeviceInterfaceA",4,0,0,4},
        {"setupapi.dll","SetupDiOpenDeviceInterfaceW",4,0,0,4},
        {"setupapi.dll","SetupDiGetDeviceInterfaceDetailA",6,0,0,8},
        {"setupapi.dll","SetupDiGetDeviceInterfaceDetailW",6,0,0,8},
        {"setupapi.dll","SetupDiOpenDeviceInterfaceRegKey",4,0,0,12},
        {"setupapi.dll","SetupDiDeleteDeviceInterfaceData",2},
        {"setupapi.dll","SetupDiCreateDeviceInfoA",7,0,0,0x20},{"setupapi.dll","SetupDiCreateDeviceInfoW",7,0,0,0x20},
        {"setupapi.dll","SetupDiSetDeviceRegistryPropertyA",5,0,0,0x14},{"setupapi.dll","SetupDiSetDeviceRegistryPropertyW",5,0,0,0x14},
        {"setupapi.dll","SetupDiSetClassInstallParamsA",4,0,0,8},{"setupapi.dll","SetupDiSetClassInstallParamsW",4,0,0,8},
        {"setupapi.dll","SetupDiGetClassInstallParamsA",5,0,0,8},{"setupapi.dll","SetupDiGetClassInstallParamsW",5,0,0,8},
        {"setupapi.dll","SetupCopyOEMInfA",8,0,0,0x2c},{"setupapi.dll","SetupCopyOEMInfW",8,0,0,0x2c},
        {"setupapi.dll","SetupUninstallOEMInfA",3,0,0,2},{"setupapi.dll","SetupUninstallOEMInfW",3,0,0,2},
        {"setupapi.dll","SetupDiGetDriverInfoDetailA",6,0,0,0x10},{"setupapi.dll","SetupDiGetDriverInfoDetailW",6,0,0,0x10},
        {"newdev.dll","DiUninstallDevice",5,0,0,8},
        // windows_device_driver_install.inc：在指定裝置安裝驅動、回復備份驅動、更新驅動程式對話框。
        {"newdev.dll","DiInstallDevice",6,0,0,0x10},{"newdev.dll","DiRollbackDriver",5,0,0,8},{"newdev.dll","DiShowUpdateDevice",5,0,0,8},
        {"newdev.dll","DiInstallDriverA",4,0,0,4},{"newdev.dll","DiInstallDriverW",4,0,0,4},{"newdev.dll","DiUninstallDriverA",4,0,0,4},{"newdev.dll","DiUninstallDriverW",4,0,0,4},
        {"setupapi.dll","SetupDiCallClassInstaller",3,0,0,1},{"setupapi.dll","SetupDiRegisterDeviceInfo",6,0,0,4},{"setupapi.dll","SetupDiRemoveDevice",2},
        CM_SERVICE("CM_Get_DevNode_PropertyW",6,33),
        {"cfgmgr32.dll","CM_Register_Notification",4},{"cfgmgr32.dll","CM_Unregister_Notification",1},{"cfgmgr32.dll","CM_MapCrToWin32Err",2},
        CM_SERVICE("CM_Locate_DevNodeA",3,4),CM_SERVICE("CM_Locate_DevNodeW",3,4),
        CM_SERVICE("CM_Get_Child",3,6),CM_SERVICE("CM_Get_Sibling",3,6),CM_SERVICE("CM_Get_Parent",3,6),
        // 邏輯組態／資源描述、資源衝突、移除與退出、硬體設定檔旗標（cm_resource_configuration.inc）。
        CM_SERVICE("CM_Get_First_Log_Conf",3,6),CM_SERVICE("CM_Get_First_Log_Conf_Ex",4,6),CM_SERVICE("CM_Add_Empty_Log_Conf",4,14),
        CM_SERVICE("CM_Add_Empty_Log_Conf_Ex",5,14),CM_SERVICE("CM_Get_Next_Log_Conf",3,4),CM_SERVICE("CM_Get_Next_Log_Conf_Ex",4,4),
        CM_SERVICE("CM_Free_Log_Conf",2,2),CM_SERVICE("CM_Free_Log_Conf_Ex",3,2),CM_SERVICE("CM_Get_Log_Conf_Priority",3,4),
        CM_SERVICE("CM_Get_Log_Conf_Priority_Ex",4,4),CM_SERVICE("CM_Add_Res_Des",6,52),CM_SERVICE("CM_Add_Res_Des_Ex",7,52),CM_SERVICE("CM_Get_Next_Res_Des",5,20),
        CM_SERVICE("CM_Get_Next_Res_Des_Ex",6,20),CM_SERVICE("CM_Free_Res_Des",3,4),CM_SERVICE("CM_Free_Res_Des_Ex",4,4),CM_SERVICE("CM_Get_Res_Des_Data",4,12),
        CM_SERVICE("CM_Get_Res_Des_Data_Ex",5,12),CM_SERVICE("CM_Get_Res_Des_Data_Size",3,4),CM_SERVICE("CM_Get_Res_Des_Data_Size_Ex",4,4),
        CM_SERVICE("CM_Modify_Res_Des",6,52),CM_SERVICE("CM_Modify_Res_Des_Ex",7,52),CM_SERVICE("CM_Detect_Resource_Conflict",6,43),
        CM_SERVICE("CM_Detect_Resource_Conflict_Ex",7,43),CM_SERVICE("CM_Query_Arbitrator_Free_Data",5,30),CM_SERVICE("CM_Query_Arbitrator_Free_Data_Ex",6,30),
        CM_SERVICE("CM_Query_Arbitrator_Free_Size",4,14),CM_SERVICE("CM_Query_Arbitrator_Free_Size_Ex",5,14),CM_SERVICE("CM_Get_HW_Prof_FlagsA",4,10),
        CM_SERVICE("CM_Get_HW_Prof_Flags_ExA",5,10),CM_SERVICE("CM_Get_HW_Prof_FlagsW",4,10),CM_SERVICE("CM_Get_HW_Prof_Flags_ExW",5,10),
        CM_SERVICE("CM_Get_Global_State",2,2),CM_SERVICE("CM_Get_Global_State_Ex",3,2),CM_SERVICE("CM_Move_DevNode",3,7),CM_SERVICE("CM_Move_DevNode_Ex",4,7),
        CM_SERVICE("CM_Query_And_Remove_SubTreeA",5,25),CM_SERVICE("CM_Query_And_Remove_SubTree_ExA",6,25),CM_SERVICE("CM_Query_And_Remove_SubTreeW",5,25),
        CM_SERVICE("CM_Query_And_Remove_SubTree_ExW",6,25),CM_SERVICE("CM_Query_Remove_SubTree",2,3),CM_SERVICE("CM_Query_Remove_SubTree_Ex",3,3),
        CM_SERVICE("CM_Remove_SubTree",2,3),CM_SERVICE("CM_Remove_SubTree_Ex",3,3),CM_SERVICE("CM_Setup_DevNode",2,3),CM_SERVICE("CM_Setup_DevNode_Ex",3,3),
        CM_SERVICE("CM_Run_Detection",1,1),CM_SERVICE("CM_Run_Detection_Ex",2,1),
        {"setupapi.dll","CM_Free_Log_Conf_Handle",1},{"cfgmgr32.dll","CM_Free_Log_Conf_Handle",1},{"setupapi.dll","CM_Free_Res_Des_Handle",1},{"cfgmgr32.dll","CM_Free_Res_Des_Handle",1},
        {"setupapi.dll","CM_Request_Eject_PC",0},{"cfgmgr32.dll","CM_Request_Eject_PC",0},{"cfgmgr32.dll","CM_Request_Eject_PC_Ex",1},
        {"setupapi.dll","CM_Request_Device_EjectA",5,0,0,0x19},{"setupapi.dll","CM_Request_Device_EjectW",5,0,0,0x19},{"cfgmgr32.dll","CM_Request_Device_EjectA",5,0,0,0x19},{"cfgmgr32.dll","CM_Request_Device_EjectW",5,0,0,0x19},
        {"cfgmgr32.dll","CM_Request_Device_Eject_ExA",6,0,0,0x19},{"cfgmgr32.dll","CM_Request_Device_Eject_ExW",6,0,0,0x19},
        {"cfgmgr32.dll","CM_Query_Resource_Conflict_List",7,0,0,0x36},{"cfgmgr32.dll","CM_Get_Resource_Conflict_Count",2},{"cfgmgr32.dll","CM_Get_Resource_Conflict_DetailsA",3,0,0,2},
        {"cfgmgr32.dll","CM_Get_Resource_Conflict_DetailsW",3,0,0,2},{"cfgmgr32.dll","CM_Free_Resource_Conflict_Handle",1},
        {"cfgmgr32.dll","CM_Get_DevNode_Custom_PropertyA",6,0,0,0x21},{"cfgmgr32.dll","CM_Get_DevNode_Custom_Property_ExA",7,0,0,0x21},
        {"cfgmgr32.dll","CM_Get_DevNode_Custom_PropertyW",6,0,0,0x21},{"cfgmgr32.dll","CM_Get_DevNode_Custom_Property_ExW",7,0,0,0x21},
        CM_SERVICE("CM_Get_Depth",3,6),CM_SERVICE("CM_Get_Depth_Ex",4,6),
        CM_SERVICE("CM_Get_DevNode_Status",4,12),
        CM_SERVICE("CM_Enable_DevNode",2,3),CM_SERVICE("CM_Disable_DevNode",2,3),
        CM_SERVICE("CM_Enable_DevNode_Ex",3,3),CM_SERVICE("CM_Disable_DevNode_Ex",3,3),
        CM_SERVICE("CM_Get_Device_IDA",4,13),CM_SERVICE("CM_Get_Device_IDW",4,13),CM_SERVICE("CM_Get_Device_ID_Size",3,6),
        CM_SERVICE("CM_Get_Device_ID_ListA",4,12),CM_SERVICE("CM_Get_Device_ID_ListW",4,12),
        CM_SERVICE("CM_Get_Device_ID_List_SizeA",3,4),CM_SERVICE("CM_Get_Device_ID_List_SizeW",3,4),
        CM_SERVICE("CM_Get_DevNode_Registry_PropertyA",6,35),CM_SERVICE("CM_Get_DevNode_Registry_PropertyW",6,35),
        CM_SERVICE("CM_Open_DevNode_Key",6,47),
        CM_SERVICE("CM_Get_Device_Interface_List_SizeA",4,8),CM_SERVICE("CM_Get_Device_Interface_List_SizeW",4,8),
        CM_SERVICE("CM_Get_Device_Interface_ListA",5,0x18),CM_SERVICE("CM_Get_Device_Interface_ListW",5,0x18),
        CM_SERVICE("CM_Get_Device_Interface_PropertyW",6,0x20),CM_SERVICE("CM_Get_Device_Interface_Property_ExW",7,0x20),
        CM_SERVICE("CM_Get_Device_Interface_Property_KeysW",4,0x8),CM_SERVICE("CM_Get_Device_Interface_Property_Keys_ExW",5,0x8),
        CM_SERVICE("CM_Set_Device_Interface_PropertyW",6,0x34),CM_SERVICE("CM_Set_Device_Interface_Property_ExW",7,0x34),
        // CM_*_Ex：基本版加上最後一個 hMachine，窄引數遮罩與基本版相同。
        CM_SERVICE("CM_Get_Child_Ex",4,6),CM_SERVICE("CM_Get_Parent_Ex",4,6),CM_SERVICE("CM_Get_Sibling_Ex",4,6),CM_SERVICE("CM_Get_DevNode_Status_Ex",5,12),
        CM_SERVICE("CM_Get_Device_ID_ExA",5,13),CM_SERVICE("CM_Get_Device_ID_ExW",5,13),CM_SERVICE("CM_Get_Device_ID_Size_Ex",4,6),
        CM_SERVICE("CM_Get_Device_ID_List_ExA",5,12),CM_SERVICE("CM_Get_Device_ID_List_ExW",5,12),CM_SERVICE("CM_Get_Device_ID_List_Size_ExA",4,4),CM_SERVICE("CM_Get_Device_ID_List_Size_ExW",4,4),
        CM_SERVICE("CM_Get_DevNode_Registry_Property_ExA",7,35),CM_SERVICE("CM_Get_DevNode_Registry_Property_ExW",7,35),CM_SERVICE("CM_Get_DevNode_Property_ExW",7,33),
        CM_SERVICE("CM_Locate_DevNode_ExA",4,4),CM_SERVICE("CM_Locate_DevNode_ExW",4,4),CM_SERVICE("CM_Open_DevNode_Key_Ex",7,47),
        CM_SERVICE("CM_Get_Device_Interface_List_ExA",6,0x18),CM_SERVICE("CM_Get_Device_Interface_List_ExW",6,0x18),
        CM_SERVICE("CM_Get_Device_Interface_List_Size_ExA",5,8),CM_SERVICE("CM_Get_Device_Interface_List_Size_ExW",5,8),
        CM_SERVICE("CM_Reenumerate_DevNode",2,3),CM_SERVICE("CM_Reenumerate_DevNode_Ex",3,3),
        CM_SERVICE("CM_Connect_MachineA",2,0),CM_SERVICE("CM_Connect_MachineW",2,0),CM_SERVICE("CM_Disconnect_Machine",1,0),CM_SERVICE("CM_Get_Version",0,0),CM_SERVICE("CMP_WaitNoPendingInstallEvents",1,1),
        CM_SERVICE("CM_Enumerate_EnumeratorsA",4,9),CM_SERVICE("CM_Enumerate_EnumeratorsW",4,9),CM_SERVICE("CM_Enumerate_Enumerators_ExA",5,9),CM_SERVICE("CM_Enumerate_Enumerators_ExW",5,9),
        CM_SERVICE("CM_Get_Device_Interface_AliasA",5,16),CM_SERVICE("CM_Get_Device_Interface_AliasW",5,16),
        CM_SERVICE("CM_Get_Device_Interface_Alias_ExA",6,16),CM_SERVICE("CM_Get_Device_Interface_Alias_ExW",6,16),
        CM_SERVICE("CM_Enumerate_Classes",3,5),CM_SERVICE("CM_Enumerate_Classes_Ex",4,5),
        CM_SERVICE("CM_Set_HW_Prof",2,3),CM_SERVICE("CM_Set_HW_Prof_Ex",3,3),CM_SERVICE("CM_Set_HW_Prof_FlagsA",4,14),CM_SERVICE("CM_Set_HW_Prof_FlagsW",4,14),
        CM_SERVICE("CM_Set_HW_Prof_Flags_ExA",5,14),CM_SERVICE("CM_Set_HW_Prof_Flags_ExW",5,14),CM_SERVICE("CM_Set_DevNode_Problem",3,7),CM_SERVICE("CM_Set_DevNode_Problem_Ex",4,7),
        CM_SERVICE("CM_Register_Device_Driver",2,3),CM_SERVICE("CM_Register_Device_Driver_Ex",3,3),CM_SERVICE("CM_Delete_Class_Key",2,2),CM_SERVICE("CM_Delete_Class_Key_Ex",3,2),
        CM_SERVICE("CM_Delete_DevNode_Key",3,7),CM_SERVICE("CM_Delete_DevNode_Key_Ex",4,7),
        CM_SERVICE("CM_Set_DevNode_Registry_PropertyA",5,0x1b),CM_SERVICE("CM_Set_DevNode_Registry_PropertyW",5,0x1b),
        CM_SERVICE("CM_Set_DevNode_Registry_Property_ExA",6,0x1b),CM_SERVICE("CM_Set_DevNode_Registry_Property_ExW",6,0x1b),
        CM_SERVICE("CM_Get_Class_NameA",4,8),CM_SERVICE("CM_Get_Class_NameW",4,8),CM_SERVICE("CM_Get_Class_Name_ExA",5,8),CM_SERVICE("CM_Get_Class_Name_ExW",5,8),
        CM_SERVICE("CM_Reset_Children_Marks",2,3),CM_SERVICE("CM_Reset_Children_Marks_Ex",3,3),CM_SERVICE("CM_Remove_Unmarked_Children",2,3),CM_SERVICE("CM_Remove_Unmarked_Children_Ex",3,3),
        CM_SERVICE("CM_Get_Class_Key_NameA",4,8),CM_SERVICE("CM_Get_Class_Key_NameW",4,8),CM_SERVICE("CM_Get_Class_Key_Name_ExA",5,8),CM_SERVICE("CM_Get_Class_Key_Name_ExW",5,8),
        CM_SERVICE("CM_Open_Class_KeyA",6,0x2c),CM_SERVICE("CM_Open_Class_KeyW",6,0x2c),CM_SERVICE("CM_Open_Class_Key_ExA",7,0x2c),CM_SERVICE("CM_Open_Class_Key_ExW",7,0x2c),
        CM_SERVICE("CM_Get_Class_Registry_PropertyA",7,0x22),CM_SERVICE("CM_Get_Class_Registry_PropertyW",7,0x22),CM_SERVICE("CM_Set_Class_Registry_PropertyA",6,0x1a),CM_SERVICE("CM_Set_Class_Registry_PropertyW",6,0x1a),
        {"cfgmgr32.dll","CM_Open_Device_Interface_KeyA",5,0,0,0x16},{"cfgmgr32.dll","CM_Open_Device_Interface_KeyW",5,0,0,0x16},{"cfgmgr32.dll","CM_Open_Device_Interface_Key_ExA",6,0,0,0x16},{"cfgmgr32.dll","CM_Open_Device_Interface_Key_ExW",6,0,0,0x16},
        {"cfgmgr32.dll","CM_Delete_Device_Interface_KeyA",2,0,0,2},{"cfgmgr32.dll","CM_Delete_Device_Interface_KeyW",2,0,0,2},
        {"cfgmgr32.dll","CM_Delete_Device_Interface_Key_ExA",3,0,0,2},{"cfgmgr32.dll","CM_Delete_Device_Interface_Key_ExW",3,0,0,2},
        {"cfgmgr32.dll","DevGetObjects",8},{"cfgmgr32.dll","DevGetObjectsEx",10},{"cfgmgr32.dll","DevGetObjectProperties",7},{"cfgmgr32.dll","DevGetObjectPropertiesEx",9},
        {"cfgmgr32.dll","DevFreeObjects",2},{"cfgmgr32.dll","DevFreeObjectProperties",2},{"cfgmgr32.dll","DevFindProperty",5},
        {"cfgmgr32.dll","DevCreateObjectQuery",9},{"cfgmgr32.dll","DevCreateObjectQueryEx",11},{"cfgmgr32.dll","DevCloseObjectQuery",1},{"internal-devquery","Deliver",1},
        CM_SERVICE("CM_Get_Hardware_Profile_InfoA",3,5),CM_SERVICE("CM_Get_Hardware_Profile_InfoW",3,5),
        CM_SERVICE("CM_Get_Hardware_Profile_Info_ExA",4,5),CM_SERVICE("CM_Get_Hardware_Profile_Info_ExW",4,5),
        {"setupapi.dll","SetupDiGetHwProfileList",4,0,0,2},
        {"setupapi.dll","SetupDiGetHwProfileListExA",6,0,0,2},{"setupapi.dll","SetupDiGetHwProfileListExW",6,0,0,2},
        {"setupapi.dll","SetupDiGetHwProfileFriendlyNameA",4,0,0,5},{"setupapi.dll","SetupDiGetHwProfileFriendlyNameW",4,0,0,5},
        {"setupapi.dll","SetupDiGetHwProfileFriendlyNameExA",6,0,0,5},{"setupapi.dll","SetupDiGetHwProfileFriendlyNameExW",6,0,0,5},
        CM_SERVICE("CM_Is_Dock_Station_Present",1,0),{"cfgmgr32.dll","CM_Is_Dock_Station_Present_Ex",2,0,0,0},
        CM_SERVICE("CM_Get_Version_Ex",1,0),
        {"cfgmgr32.dll","CM_Is_Version_Available",1,0,0,1},{"cfgmgr32.dll","CM_Is_Version_Available_Ex",2,0,0,1},
        CM_SERVICE("CM_Add_IDA",3,5),CM_SERVICE("CM_Add_IDW",3,5),
        CM_SERVICE("CM_Add_ID_ExA",4,5),CM_SERVICE("CM_Add_ID_ExW",4,5),
        CM_SERVICE("CM_Create_DevNodeA",4,0xc),CM_SERVICE("CM_Create_DevNodeW",4,0xc),CM_SERVICE("CM_Create_DevNode_ExA",5,0xc),CM_SERVICE("CM_Create_DevNode_ExW",5,0xc),
        {"cfgmgr32.dll","CM_Get_DevNode_Property_Keys",4,0,0,9},{"cfgmgr32.dll","CM_Get_DevNode_Property_Keys_Ex",5,0,0,9},
        {"cfgmgr32.dll","CM_Get_Class_PropertyW",6,0,0,32},{"cfgmgr32.dll","CM_Get_Class_Property_ExW",7,0,0,32},{"cfgmgr32.dll","CM_Get_Class_Property_Keys",4,0,0,8},{"cfgmgr32.dll","CM_Get_Class_Property_Keys_Ex",5,0,0,8},
        {"cfgmgr32.dll","CM_Set_Class_PropertyW",6,0,0,0x34},{"cfgmgr32.dll","CM_Set_Class_Property_ExW",7,0,0,0x34},
        {"setupapi.dll","SetupDiGetDeviceInterfacePropertyW",8,0,0,0xa0},
        {"setupapi.dll","SetupDiGetDeviceInterfacePropertyKeys",6,0,0,0x28},{"setupapi.dll","SetupDiSetDeviceInterfacePropertyW",7,0,0,0x68},
        {"secur32.dll","GetUserNameExA",3,0,0,1},{"secur32.dll","GetUserNameExW",3,0,0,1},{"advapi32.dll","GetUserNameA",2},{"advapi32.dll","GetUserNameW",2},
        {"shlwapi.dll","IsOS",1},{"shcore.dll","IsOS",1},
        {"shlwapi.dll","SHAutoComplete",2},
        {"user32.dll","ExitWindowsEx",2},
        {"advapi32.dll","InitiateSystemShutdownA",5},{"advapi32.dll","InitiateSystemShutdownW",5},
        {"advapi32.dll","InitiateSystemShutdownExA",6},{"advapi32.dll","InitiateSystemShutdownExW",6},
        {"advapi32.dll","AbortSystemShutdownA",1},{"advapi32.dll","AbortSystemShutdownW",1},
        {"advapi32.dll","InitiateShutdownA",5},{"advapi32.dll","InitiateShutdownW",5},
        {"shell32.dll", "CommandLineToArgvW", 2}, {"kernel32.dll", "LocalFree", 1},
        {"kernel32.dll","LocalAlloc",2},{"kernel32.dll","LocalLock",1},{"kernel32.dll","LocalUnlock",1},
        {"kernel32.dll","LocalReAlloc",3},{"faultrep.dll","ReportFault",2},
        {"kernel32.dll","RtlCaptureStackBackTrace",4},{"ntdll.dll","RtlCaptureStackBackTrace",4},{"ntdll.dll","RtlWalkFrameChain",3},
        {"kernel32.dll","CaptureStackBackTrace",4},
        {"ntdll.dll","RtlGetCallersAddress",2},
        {"kernel32.dll","CreateMailslotA",4,0,0,6},{"kernel32.dll","CreateMailslotW",4,0,0,6},
        {"unicows.dll","CreateMailslotW",4,0,0,6},{"kernel32.dll","GetMailslotInfo",5},{"kernel32.dll","SetMailslotInfo",2,0,0,2},
        {"kernel32.dll","CreateNamedPipeA",8},{"kernel32.dll","CreateNamedPipeW",8},
        {"kernel32.dll","ConnectNamedPipe",2},{"kernel32.dll","DisconnectNamedPipe",1},
        {"kernel32.dll","PeekNamedPipe",6},{"kernel32.dll","TransactNamedPipe",7},
        {"kernel32.dll","SetNamedPipeHandleState",4},{"kernel32.dll","GetNamedPipeInfo",5},
        {"kernel32.dll","GetNamedPipeClientProcessId",2},{"kernel32.dll","GetNamedPipeServerProcessId",2},
        {"kernel32.dll","GetNamedPipeClientSessionId",2},{"kernel32.dll","GetNamedPipeServerSessionId",2},
        {"kernel32.dll","GetNamedPipeClientComputerNameA",3},{"kernel32.dll","GetNamedPipeClientComputerNameW",3},
        {"kernel32.dll","GetNamedPipeHandleStateA",7},{"kernel32.dll","GetNamedPipeHandleStateW",7},
        {"kernel32.dll","WaitNamedPipeA",2},{"kernel32.dll","WaitNamedPipeW",2},
        {"kernel32.dll","CallNamedPipeA",7},{"kernel32.dll","CallNamedPipeW",7},
        {"kernel32.dll","OpenFile",3},{"kernel32.dll","_lopen",2},{"kernel32.dll","_lcreat",2},{"kernel32.dll","_lclose",1},
        {"kernel32.dll","_lread",3},{"kernel32.dll","_hread",3},{"kernel32.dll","_lwrite",3},{"kernel32.dll","_hwrite",3},{"kernel32.dll","_llseek",3},
        {"kernel32.dll","LockFile",5},{"kernel32.dll","UnlockFile",5},{"kernel32.dll","LockFileEx",6},{"kernel32.dll","UnlockFileEx",5},
        {"kernel32.dll","CancelIo",1},{"kernel32.dll","CancelIoEx",2},
        {"kernel32.dll","EncodePointer",1},{"kernel32.dll","DecodePointer",1},
        {"ntdll.dll","RtlEncodePointer",1},{"ntdll.dll","RtlDecodePointer",1},
        {"crt","_encode_pointer",1},{"crt","_decode_pointer",1},{"crt","_encoded_null",0},
        {"kernel32.dll","LocalFlags",1},{"kernel32.dll","LocalSize",1},{"kernel32.dll","LocalHandle",1},
        {"kernel32.dll", "SetConsoleCtrlHandler", 2},
        {"kernel32.dll", "GetSystemDefaultLangID", 0},{"kernel32.dll", "GetUserDefaultLangID", 0},{"kernel32.dll", "GetUserDefaultUILanguage", 0},
        {"kernel32.dll","GetSystemDefaultUILanguage",0},{"kernel32.dll","GetSystemDefaultLCID",0},
        {"kernel32.dll","GetUserDefaultLocaleName",2},{"kernel32.dll","GetSystemDefaultLocaleName",2},
        {"kernel32.dll","GetUserDefaultLCID",0},
        {"kernel32.dll", "SetFileApisToOEM", 0},{"kernel32.dll", "SetFileApisToANSI", 0},{"kernel32.dll", "AreFileApisANSI", 0},{"kernel32.dll", "GetLargePageMinimum", 0},
        {"crt", "wcslen", 1}, {"crt", "wcsnlen", 2}, {"crt", "strnlen", 2}, {"crt", "memchr", 3},
        {"crt", "wcscmp", 2},{"crt", "wcsncmp", 3},{"crt", "wcsstr", 2},{"crt", "wcschr", 2},{"crt", "wcsrchr", 2},
        {"internal-mapi-hex","HexFromBin",3,0,0,2},{"internal-mapi-hex","FBinFromHex",2},
        {"internal-mapi-hex","ScBinFromHexBounded",3,0,0,4},{"internal-mapi-hex","UlFromSzHex",1},{"internal-mapi-hex","UFromSz",1},
        {"internal-mapi-buffer","MAPIAllocateBuffer",2,0,0,1},{"internal-mapi-buffer","MAPIAllocateMore",3,0,0,1},
        {"internal-mapi-buffer","MAPIFreeBuffer",1},{"internal-mapi-buffer","FreeProws",1},{"internal-mapi-buffer","FreePadrlist",1},
        {"internal-mapi-property","FBadRowSet",1},{"internal-mapi-property","FBadRow",1},
        {"internal-mapi-path","ScUNCFromLocalPath",3,0,0,4},{"internal-mapi-path","ScLocalPathFromUNC",3,0,0,4},
        {"internal-mapi-property","FBadRestriction",1},
        {"internal-mapi-property","FPropContainsProp",3,0,0,4},
        {"internal-mapi-property","FPropCompareProp",3,0,0,2},
        {"internal-mapi-property","LPropCompareProp",2},
        {"internal-mapi-property","FBadProp",1},{"internal-mapi-property","FBadEntryList",1},
        {"internal-mapi-property","FBadColumnSet",1},{"internal-mapi-property","FBadSortOrderSet",1},
        {"internal-mapi-index","ScCreateConversationIndex",4,0,0,1},{"internal-mapi-index","ScGenerateMuid",1},
        {"internal-mapi-filetime","FtAddFt",2,3},{"internal-mapi-filetime","FtSubFt",2,3},
        {"internal-mapi-filetime","FtAdcFt",3,3},
        {"internal-mapi-filetime","FtMulDw",2,2,0,1},{"internal-mapi-filetime","FtMulDwDw",2,0,0,3},
        {"internal-mapi-filetime","FtNegFt",1,1},
        {"internal-mapi-property","FEqualNames",2},{"internal-mapi-property","FBadRglpNameID",2,0,0,2},
        {"internal-mapi-property","PpropFindProp",3,0,0,6},{"internal-mapi-property","LpValFindProp",3,0,0,3},{"internal-mapi-property","FBadPropTag",1,0,0,1},
        {"internal-mapi-swap","SwapPlong",2,0,0,2},{"internal-mapi-swap","SwapPword",2,0,0,2},
        {"internal-mapi-nls","MapiCopyW",2},{"internal-mapi-nls","MapiCompareW",3},
        {"kernel32.dll","lstrlenA",1},{"kernel32.dll","lstrlenW",1},
        {"kernel32.dll","lstrcpyA",2},{"kernel32.dll","lstrcpyW",2},
        {"kernel32.dll","lstrcmpA",2},{"kernel32.dll","lstrcmpW",2},{"kernel32.dll","lstrcmpiA",2},{"kernel32.dll","lstrcmpiW",2},
        {"kernel32.dll","GetLongPathNameA",3,0,0,4},{"kernel32.dll","GetLongPathNameW",3,0,0,4},
        {"kernel32.dll","GetShortPathNameA",3,0,0,0x4},{"kernel32.dll","GetShortPathNameW",3,0,0,0x4},
        {"kernel32.dll","lstrcpynA",3},{"kernel32.dll","lstrcpynW",3},
        {"kernel32.dll","lstrcatA",2},{"kernel32.dll","lstrcatW",2},
        {"crt", "__std_exception_copy", 2}, {"crt", "__std_exception_destroy", 1}, {"crt", "_strdup", 1}, {"crt", "strspn", 2}, {"crt", "strcspn", 2},
        
        
        
        
        
        
        
        {"crt", "_fileno", 1}, 
        {"crt", "rand_s", 1}, {"crt", "rand", 0}, {"crt", "srand", 1},
#define CRT_RANDOM_PAIR(dll) {dll,"rand",0,0,0,0,true},{dll,"srand",1,0,0,0,true},
#define CRT_RANDOM_Legacy(dll) CRT_RANDOM_PAIR(dll)
#define CRT_RANDOM_Secure(dll) CRT_RANDOM_PAIR(dll)
#define CRT_RANDOM_Iso(dll) CRT_RANDOM_PAIR(dll)
#define CRT_RANDOM_Native(dll)
#define CRT_TOKEN_PROVIDER(dll,slot,version) CRT_RANDOM_##version(dll)
#include "crt_token_profiles.inc"
#undef CRT_TOKEN_PROVIDER
#undef CRT_RANDOM_Native
#undef CRT_RANDOM_Iso
#undef CRT_RANDOM_Secure
#undef CRT_RANDOM_Legacy
#undef CRT_RANDOM_PAIR
        {"crt", "qsort", 4}, {"crt", "bsearch", 5}, {"crt","qsort_s",5},{"crt","bsearch_s",6},{"crt","_lfind",5},{"crt","_lfind_s",6},{"crt","_lsearch",5},{"crt","_lsearch_s",6},
        {"crt", "setlocale", 2}, {"crt", "_wsetlocale", 2}, {"crt", "localeconv", 0}, {"crt", "___lc_codepage_func", 0}, {"crt", "___lc_collate_cp_func", 0},
        {"crt", "___mb_cur_max_func", 0}, {"crt", "__mb_cur_max_func", 0}, {"crt", "_lock", 1}, {"crt", "_unlock", 1},
        {"crt", "__lconv_init", 0},
        {"crt", "wcrtomb", 3}, {"crt", "wctomb", 2},
        {"crt", "___lc_locale_name_func", 0}, {"crt", "__pctype_func", 0}, {"crt", "___lc_handle_func", 0}, {"crt", "___setlc_active_func", 0}, {"crt", "___unguarded_readlc_active_add_func", 0}, 
        
        {"crt", "btowc", 1}, {"crt", "wctob", 1}, {"crt", "mbrtowc", 4}, {"crt", "mbrlen", 3}, {"crt", "mbtowc", 3}, {"crt", "mblen", 2}, {"crt", "mbsinit", 1},
        {"crt", "_lock_locales", 0}, {"crt", "_unlock_locales", 0}, {"crt", "_lock_file", 1}, {"crt", "_unlock_file", 1}, 
        {"ucrtbase.dll","_fullpath",3,0,0,0,true},{"ucrtbase.dll","_getcwd",2,0,0,0,true},
        {"ucrtbase.dll","_getdcwd",3,0,0,0,true},
        {"crt", "_fullpath", 3}, {"crt", "_wfullpath", 3}, {"crt", "_getcwd", 2}, {"crt", "_wgetcwd", 2},
        {"crt", "_getdrive", 0}, {"crt", "_getdcwd", 3}, {"crt", "_wgetdcwd", 3},
        {"crt", "_getdcwd_nolock", 3}, {"crt", "_wgetdcwd_nolock", 3},
        {"kernel32.dll", "GetCurrentDirectoryA", 2}, {"kernel32.dll", "GetCurrentDirectoryW", 2},
        {"kernel32.dll", "GetFullPathNameA", 4}, {"kernel32.dll", "GetFullPathNameW", 4},
        {"user32.dll","CharToOemA",2},{"user32.dll","CharToOemW",2},
        {"user32.dll","CharToOemBuffA",3},{"user32.dll","CharToOemBuffW",3},
        {"user32.dll","OemToCharA",2},{"user32.dll","OemToCharW",2},
        {"user32.dll","OemToCharBuffA",3},{"user32.dll","OemToCharBuffW",3},
        {"kernel32.dll", "MultiByteToWideChar", 6}, {"kernel32.dll", "WideCharToMultiByte", 8},
        {"kernel32.dll", "GetLocaleInfoA", 4},{"kernel32.dll", "GetLocaleInfoW", 4},{"kernel32.dll", "IsValidCodePage", 1}, {"kernel32.dll", "GetCPInfo", 2}, {"kernel32.dll", "GetCPInfoExA", 3}, {"kernel32.dll", "GetCPInfoExW", 3}, {"kernel32.dll", "GetOEMCP", 0},
        {"kernel32.dll","GetLocaleInfoEx",4},
        {"kernel32.dll","GetSystemFirmwareTable",4},{"kernel32.dll","EnumSystemFirmwareTables",3},{"kernel32.dll","GetFirmwareType",1},
        {"kernel32.dll","GetFirmwareEnvironmentVariableA",4},{"kernel32.dll","GetFirmwareEnvironmentVariableW",4},{"kernel32.dll","GetFirmwareEnvironmentVariableExA",5},{"kernel32.dll","GetFirmwareEnvironmentVariableExW",5},
        {"dbgeng.dll","DebugCreate",2},{"dbgeng.dll","DebugCreateEx",3},{"dbgeng.dll","DebugConnect",3},{"dbgeng.dll","DebugConnectWide",3},
        {"tbs.dll","Tbsi_GetDeviceInfo",2},{"tbs.dll","Tbsi_Context_Create",2},{"tbs.dll","Tbsip_Context_Close",1},{"tbs.dll","Tbsip_Submit_Command",7},{"tbs.dll","Tbsi_Revoke_Attestation",0},
        {"tbs.dll","Tbsip_Cancel_Commands",1},{"tbs.dll","Tbsi_Physical_Presence_Command",5,0,0,0x4},{"tbs.dll","Tbsi_Get_TCG_Log",3},{"tbs.dll","Tbsi_Get_OwnerAuth",4,0,0,0x2},
        {"tbs.dll","Tbsi_Get_TCG_Log_Ex",3,0,0,0x1},{"tbs.dll","Tbsi_Create_Windows_Key",1,0,0,0x1},{"tbs.dll","Tbsi_Is_Tpm_Present",0},{"tbs.dll","GetDeviceID",4,0,0,0x2},{"tbs.dll","GetDeviceIDString",4,0,0,0x2},
        {"kernel32.dll","SetFirmwareEnvironmentVariableA",4},{"kernel32.dll","SetFirmwareEnvironmentVariableW",4},{"kernel32.dll","SetFirmwareEnvironmentVariableExA",5},{"kernel32.dll","SetFirmwareEnvironmentVariableExW",5},
        {"kernel32.dll", "IsDBCSLeadByteEx", 2},
        {"kernel32.dll", "IsWow64Process", 2}, {"kernel32.dll", "IsWow64Process2", 3},
        {"kernel32.dll", "GetCurrentProcess", 0}, {"kernel32.dll", "GetCurrentThread", 0},
        {"kernel32.dll", "DuplicateHandle", 7, 0, 0, 0x70}, {"kernel32.dll", "GetThreadPriorityBoost", 2}, {"kernel32.dll", "SetThreadPriorityBoost", 2}, {"kernel32.dll", "GetThreadPriority", 1}, {"kernel32.dll", "SetThreadPriority", 2},
        {"kernel32.dll", "SetStdHandle", 2},
        {"kernel32.dll", "ReadConsoleA", 5}, {"kernel32.dll", "ReadConsoleW", 5},
        {"kernel32.dll", "WriteConsoleA", 5}, {"kernel32.dll", "WriteConsoleW", 5}, {"kernel32.dll", "SetConsoleMode", 2},
        {"kernel32.dll", "SetConsoleCP", 1}, {"kernel32.dll", "SetConsoleOutputCP", 1}, {"kernel32.dll", "GetConsoleCP", 0}, {"kernel32.dll", "GetConsoleOutputCP", 0}, {"kernel32.dll", "GetConsoleMode", 2}, {"kernel32.dll", "GetFileType", 1}, {"kernel32.dll", "GetHandleInformation", 2},
        {"kernel32.dll", "SetHandleInformation", 3},{"kernel32.dll", "GetConsoleScreenBufferInfo", 2},
        {"psapi.dll","EnumProcessModules",4},{"kernel32.dll","K32EnumProcessModules",4},
        {"psapi.dll","EnumProcesses",3},{"kernel32.dll","K32EnumProcesses",3},
        {"kernel32.dll","GetCurrentApplicationUserModelId",2},{"kernel32.dll","GetCurrentPackageId",2},{"kernel32.dll","GetCurrentPackageFullName",2},
        {"kernel32.dll","GetCurrentPackageFamilyName",2},{"kernel32.dll","GetCurrentPackagePath",2},{"kernel32.dll","GetCurrentPackagePath2",3},
        {"kernel32.dll","PackageFamilyNameFromFullName",3},{"kernel32.dll","PackageNameAndPublisherIdFromFamilyName",5},
        {"kernel32.dll","GetCurrentPackageInfo",4},{"kernel32.dll","GetCurrentPackageInfo2",5},
        {"kernel32.dll","TryCreatePackageDependency",8,4},{"kernel32.dll","DeletePackageDependency",1},
        {"kernel32.dll","AddPackageDependency",5},{"kernel32.dll","RemovePackageDependency",1},
        {"kernel32.dll","GetResolvedPackageFullNameForPackageDependency",2},{"kernel32.dll","GetIdForPackageDependencyContext",2},{"kernel32.dll","GetPackageGraphRevisionId",0},
        {"psapi.dll","EnumProcessModulesEx",5},{"kernel32.dll","K32EnumProcessModulesEx",5},
        {"psapi.dll","GetModuleInformation",4},{"kernel32.dll","K32GetModuleInformation",4},
        {"kernel32.dll","QueryFullProcessImageNameA",4},{"kernel32.dll","QueryFullProcessImageNameW",4},
        {"psapi.dll","GetProcessImageFileNameA",3},{"psapi.dll","GetProcessImageFileNameW",3},
        {"kernel32.dll","K32GetProcessImageFileNameA",3},{"kernel32.dll","K32GetProcessImageFileNameW",3},
        {"psapi.dll","GetModuleBaseNameA",4},{"psapi.dll","GetModuleBaseNameW",4},
        {"kernel32.dll","K32GetModuleBaseNameA",4},{"kernel32.dll","K32GetModuleBaseNameW",4},
        {"psapi.dll","GetModuleFileNameExA",4},{"psapi.dll","GetModuleFileNameExW",4},
        {"kernel32.dll","K32GetModuleFileNameExA",4},{"kernel32.dll","K32GetModuleFileNameExW",4},
        {"kernel32.dll", "GetModuleFileNameA", 3}, {"kernel32.dll", "GetModuleFileNameW", 3},
        {"kernel32.dll", "GetModuleHandleA", 1}, {"kernel32.dll", "GetModuleHandleW", 1}, {"kernel32.dll", "GetProcAddress", 2},
        {"kernel32.dll", "LoadLibraryExW", 3}, {"kernel32.dll", "LoadLibraryExA", 3},
        {"kernel32.dll", "SetDllDirectoryA", 1}, {"kernel32.dll", "SetDllDirectoryW", 1},
        {"kernel32.dll", "SetDefaultDllDirectories", 1}, {"kernel32.dll", "AddDllDirectory", 1}, {"kernel32.dll", "RemoveDllDirectory", 1},
        {"kernel32.dll", "GetDllDirectoryA", 2}, {"kernel32.dll", "GetDllDirectoryW", 2},
        {"kernel32.dll", "GetModuleHandleExA", 3},{"kernel32.dll", "GetModuleHandleExW", 3},{"kernel32.dll", "FreeLibrary", 1}, {"kernel32.dll", "LoadLibraryW", 1}, {"kernel32.dll", "LoadLibraryA", 1}, {"kernel32.dll", "DisableThreadLibraryCalls", 1},
        {"bcryptprimitives.dll", "ProcessPrng", 2}, {"ntdll.dll", "RtlGetCurrentPeb", 0}, {"internal-ntdll-teb", "NtCurrentTeb", 0}, {"ntdll.dll", "RtlGetVersion", 1}, {"kernel32.dll", "GetVersionExA", 1}, {"kernel32.dll", "GetVersionExW", 1}, {"kernel32.dll", "GetVersion", 0}, {"kernel32.dll", "GetProductInfo", 5},
        {"kernel32.dll","VerSetConditionMask",3,1},{"ntdll.dll","VerSetConditionMask",3,1},
        {"kernel32.dll","VerifyVersionInfoA",3,4},{"kernel32.dll","VerifyVersionInfoW",3,4},{"ntdll.dll","RtlVerifyVersionInfo",3,4},
        {"ntdll.dll","RtlGetNtVersionNumbers",3},
        {"kernel32.dll","RegisterAppStateChangeNotification",3},{"kernel32.dll","UnregisterAppStateChangeNotification",1},
        {"twinapi.appcore.dll","RegisterAppConstrainedChangeNotification",3},{"twinapi.appcore.dll","UnregisterAppConstrainedChangeNotification",1},
        {"ntdll.dll","RtlGetDeviceFamilyInfoEnum",3},{"ntdll.dll","RtlConvertDeviceFamilyInfoToString",4},{"kernel32.dll","GetIntegratedDisplaySize",1},
        {"kernel32.dll", "GetSystemInfo", 1}, {"kernel32.dll", "GetNativeSystemInfo", 1},
        {"kernel32.dll", "GetSystemDirectoryA", 2}, {"kernel32.dll", "GetSystemDirectoryW", 2},
        {"kernel32.dll", "GetSystemWow64DirectoryA", 2}, {"kernel32.dll", "GetSystemWow64DirectoryW", 2},
        {"kernel32.dll", "GetSystemWow64Directory2A", 3, 0, 0, 0x6}, {"kernel32.dll", "GetSystemWow64Directory2W", 3, 0, 0, 0x6},
        {"kernel32.dll", "GetWindowsDirectoryA", 2}, {"kernel32.dll", "GetWindowsDirectoryW", 2},
        {"kernel32.dll", "GetSystemWindowsDirectoryA", 2}, {"kernel32.dll", "GetSystemWindowsDirectoryW", 2},
        {"powrprof.dll", "PowerGetActiveScheme", 2}, {"powrprof.dll", "CallNtPowerInformation", 5}, {"rpcrt4.dll", "UuidToStringA", 2}, {"rpcrt4.dll", "UuidToStringW", 2}, {"rpcrt4.dll", "RpcStringFreeA", 1}, {"rpcrt4.dll", "RpcStringFreeW", 1}, {"rpcrt4.dll", "UuidCreate", 1}, {"rpcrt4.dll", "UuidCreateSequential", 1}, {"ole32.dll", "OleBuildVersion", 0}, {"ole32.dll", "CoBuildVersion", 0}, {"ole32.dll", "CoFileTimeNow", 1}, {"ole32.dll", "CoGetCurrentProcess", 0}, {"ole32.dll", "CoCreateGuid", 1}, {"kernel32.dll", "SetHandleCount", 1}, {"kernel32.dll", "GetThreadErrorMode", 0}, {"kernel32.dll", "SetThreadErrorMode", 2}, {"kernel32.dll", "DelayLoadFailureHook", 2}, {"kernel32.dll", "ResolveDelayLoadedAPI", 6}, {"internal-stack-probe", "__chkstk", 0}, {"internal-stack-probe", "_chkstk", 0}, {"kernel32.dll", "GetErrorMode", 0}, {"kernel32.dll", "SetErrorMode", 1},
        {"kernel32.dll", "WerGetFlags", 2}, {"kernel32.dll", "WerSetFlags", 1},
        
        
        {"kernel32.dll", "CreateWaitableTimerExA", 4,0,0,12}, {"kernel32.dll", "CreateWaitableTimerExW", 4,0,0,12},
        {"kernel32.dll", "CreateWaitableTimerA", 3,0,0,2}, {"kernel32.dll", "CreateWaitableTimerW", 3,0,0,2},
        {"kernel32.dll", "OpenWaitableTimerA", 3,0,0,3}, {"kernel32.dll", "OpenWaitableTimerW", 3,0,0,3},
        {"kernel32.dll", "IsDebuggerPresent", 0}, {"kernel32.dll", "IsProcessorFeaturePresent", 1},
        {"kernel32.dll", "GetEnabledXStateFeatures", 0}, {"ntdll.dll", "RtlGetEnabledExtendedFeatures", 1, 1},
        
        
        
        {"shlwapi.dll", "PathFindNextComponentA", 1}, {"shlwapi.dll", "PathFindNextComponentW", 1},
        {"shlwapi.dll", "PathGetCharTypeA", 1}, {"shlwapi.dll", "PathGetCharTypeW", 1}, {"shlwapi.dll", "StrTrimA", 2}, {"shlwapi.dll", "StrTrimW", 2},
        {"shlwapi.dll", "StrCmpLogicalW", 2}, {"shlwapi.dll", "StrCmpA", 2}, {"shlwapi.dll", "StrCmpW", 2},
        {"shlwapi.dll", "StrCmpIA", 2}, {"shlwapi.dll", "StrCmpIW", 2},
        {"shlwapi.dll", "StrCmpNA", 3}, {"shlwapi.dll", "StrCmpNW", 3},
        {"shlwapi.dll", "StrCmpNIA", 3}, {"shlwapi.dll", "StrCmpNIW", 3},
        {"shlwapi.dll", "StrStrA", 2}, {"shlwapi.dll", "StrStrW", 2},
        {"shlwapi.dll", "StrStrIA", 2}, {"shlwapi.dll", "StrStrIW", 2},
        {"shlwapi.dll", "StrStrNW", 3}, {"shlwapi.dll", "StrStrNIW", 3},
        {"kernel32.dll", "CreateSemaphoreA", 4}, {"kernel32.dll", "CreateSemaphoreW", 4}, {"kernel32.dll", "ReleaseSemaphore", 3},
        {"kernel32.dll", "CreateSemaphoreExA", 6,0,0,54}, {"kernel32.dll", "CreateSemaphoreExW", 6,0,0,54},
        {"kernel32.dll", "OpenSemaphoreA", 3,0,0,3}, {"kernel32.dll", "OpenSemaphoreW", 3,0,0,3},
        {"kernel32.dll", "CreateMutexA", 3}, {"kernel32.dll", "CreateMutexW", 3}, {"kernel32.dll", "ReleaseMutex", 1},
        {"kernel32.dll", "CreateMutexExA", 4}, {"kernel32.dll", "CreateMutexExW", 4}, {"kernel32.dll", "OpenMutexA", 3}, {"kernel32.dll", "OpenMutexW", 3},
        {"kernel32.dll", "CreateEventExA", 4}, {"kernel32.dll", "CreateEventExW", 4}, {"kernel32.dll", "CreateEventA", 4}, {"kernel32.dll", "CreateEventW", 4}, {"kernel32.dll", "SetEvent", 1}, {"kernel32.dll", "ResetEvent", 1}, {"kernel32.dll", "PulseEvent", 1},
        {"kernel32.dll", "OpenEventA", 3}, {"kernel32.dll", "OpenEventW", 3},
        
        {"setupapi.dll","SetupDiClassGuidsFromNameA",4},{"setupapi.dll","SetupDiClassGuidsFromNameExA",6},
        {"setupapi.dll","SetupDiClassGuidsFromNameW",4},{"setupapi.dll","SetupDiClassGuidsFromNameExW",6},
        {"setupapi.dll","SetupDiClassNameFromGuidA",4},{"setupapi.dll","SetupDiClassNameFromGuidExA",6},
        {"setupapi.dll","SetupDiClassNameFromGuidW",4},{"setupapi.dll","SetupDiClassNameFromGuidExW",6},
        {"setupapi.dll","SetupDiGetClassDescriptionA",4},{"setupapi.dll","SetupDiGetClassDescriptionExA",6},
        {"setupapi.dll","SetupDiGetClassDescriptionW",4},{"setupapi.dll","SetupDiGetClassDescriptionExW",6},
        {"setupapi.dll","SetupDiBuildClassInfoList",4},{"setupapi.dll","SetupDiBuildClassInfoListExA",6},{"setupapi.dll","SetupDiBuildClassInfoListExW",6},
        {"setupapi.dll","SetupDiOpenClassRegKey",2},{"setupapi.dll","SetupDiOpenClassRegKeyExA",5},{"setupapi.dll","SetupDiOpenClassRegKeyExW",5},
    };
#undef CM_SERVICE
    return table;
}
// CRT 與內建 C++ 例外物件共用訊息配置、複製及銷毀，保留 ABI padding。
std::uint64_t WindowsServices::crt_duplicate_string(GuestMemory& memory,std::uint64_t source,bool wide){
    std::vector<std::uint8_t> bytes;
    if(wide)bytes=utf16_bytes(read_utf16(memory,GuestAddress{source}));
    else {const auto text=read_ansi(memory,source);bytes.assign(text.begin(),text.end());bytes.push_back(0);}
    const auto result=allocate_heap(memory,bytes.size());
    if(!result)memory.store(GuestAddress{runtime_.errno_cell},32,12);
    else memory.write(GuestAddress{result},bytes);
    return result;
}
void WindowsServices::crt_exception_data(GuestState& state,GuestMemory& memory,std::uint64_t source,std::uint64_t destination,bool destroy){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    memory.check(GuestAddress{destination},unit+1,Access::Write);
    const auto text=memory.load(GuestAddress{source},bits);const bool owned=memory.load(GuestAddress{source+unit},8)!=0;
    if(destroy){
        if(owned && text)(void)free_heap(memory,text,state);
        memory.store(GuestAddress{destination},bits,0);memory.store(GuestAddress{destination+unit},8,0);
    }else {
        const auto copy=owned && text?crt_duplicate_string(memory,text):text;
        memory.store(GuestAddress{destination},bits,copy);memory.store(GuestAddress{destination+unit},8,owned && text && copy?1:0);
    }
}
// GetSystemFirmwareTable／EnumSystemFirmwareTables 與 NtQuerySystemInformation(SystemFirmwareTableInformation) 共用：
// table 為空時列出識別碼。傳回 Win32 錯誤碼。
std::uint32_t WindowsServices::firmware_table(GuestMemory& memory,std::uint32_t provider,std::optional<std::uint32_t> table_id,
                                              std::vector<std::uint8_t>& bytes){
    const bool enumerate=!table_id;const auto id=table_id.value_or(0);bytes.clear();
    if(provider==0x52534d42U){
        if(enumerate)bytes.resize(4);
        else {
            const auto info=filesystem_.information("C:\\"); // SMBIOS 只有一份表，不看識別碼（呼叫端常未初始化這個欄位）。
            bytes=virtual_firmware::smbios(memory.processor_count(),installed_physical_memory(memory),info.metadata.id^(info.metadata.device<<32),guest_processor_information(memory),visible_processors(runtime_.processor_count,x86_).slots);
        }
    }else if(provider==0x41435049U || provider==0x4649524dU){
        const bool acpi=provider==0x41435049U;
        const std::string directory=std::string("C:/ProgramData/MacWin/Firmware/")+(acpi?"ACPI/":"FIRM/");
        const auto read_table=[&](const std::string& path,std::vector<std::uint8_t>& data)->unsigned{
            const auto info=filesystem_.information(path);if(info.error)return info.error;
            if(info.metadata.attributes&0x10U || info.metadata.size>(acpi?1024U*1024U:128U*1024U))return 13;
            const auto file=filesystem_.open(path);if(file.error)return file.error;if(!file.bytes)return 13;data=*file.bytes;
            return acpi && !virtual_firmware::acpi_valid(data)?13U:0U;
        };
        if(enumerate){
            const auto files=filesystem_.list(directory+(acpi?"*.dat":"*.bin"));
            if(files.error && files.error!=2 && files.error!=3)return files.error;
            for(const auto& entry:files.entries){
                if(entry.metadata.attributes&0x10U)continue;
                std::vector<std::uint8_t> data;const auto error=read_table(directory+entry.name,data);if(error)return error;
                std::uint32_t table=0;
                if(acpi){if(data.size()<4)return 13;for(unsigned i=0;i<4;++i)table|=std::uint32_t{data[i]}<<(i*8);}
                else {
                    if(entry.name.size()!=12)continue;
                    bool valid=true;for(unsigned i=0;i<8;++i){auto c=entry.name[i];if(c>='A' && c<='F')c=static_cast<char>(c+32);const unsigned digit=c>='0' && c<='9'?static_cast<unsigned>(c-'0'):c>='a' && c<='f'?static_cast<unsigned>(10+c-'a'):16U;
                        if(digit>=16){valid=false;break;}table=(table<<4)|digit;}if(!valid)continue;
                }
                for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(table>>(i*8)));
            }
        }else {
            if(acpi){
                const auto files=filesystem_.list(directory+"*.dat");
                if(files.error)return files.error==2 || files.error==3?1168:files.error;
                bool found=false;
                for(const auto& entry:files.entries){
                    if(entry.metadata.attributes&0x10U)continue;
                    std::vector<std::uint8_t> data;const auto error=read_table(directory+entry.name,data);if(error)return error;
                    std::uint32_t signature=0;for(unsigned i=0;i<4;++i)signature|=std::uint32_t{data[i]}<<(i*8);
                    if(signature==id){bytes=std::move(data);found=true;break;}
                }
                if(!found)return 1168;
            }else{
                std::string filename;constexpr char hex[]="0123456789abcdef";
                for(int shift=28;shift>=0;shift-=4)filename+=hex[(id>>shift)&15];filename+=".bin";
                const auto error=read_table(directory+filename,bytes);if(error)return error==2 || error==3?1168:error;
            }
        }
    }else return 1;
    return 0;
}
std::optional<std::uint32_t> WindowsServices::invoke_compatibility(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    if(service.family=="resutils.dll")return invoke_resutils(state,memory,service);
#include "cabinet_fdi.inc"
#include "cabinet_fci.inc"
#include "ras_client.inc"
#include "tapi_client.inc"
#include "nt_port_misc.inc"
#include "rtutils_wait_server.inc"
#include "mspatcha_apply.inc"
#include "misc_small_entries.inc"
#include "amsi_sfc.inc"
#include "snmp_utilities.inc"
#include "wsd_xml_helpers.inc"
#include "wsd_linked_memory.inc"
#include "restart_manager.inc"
#include "difx_driver_packages.inc"
    if(service.symbol=="GetFileType")if(const auto native=invoke_native_file_information(state,memory,service)){
        WindowsCall(state,memory,service).return_to(state,*native);return std::nullopt;
    }
    if(service.symbol.starts_with("CreateSemaphore") || service.symbol.starts_with("OpenSemaphore") || service.symbol.starts_with("CreateWaitableTimer") || service.symbol.starts_with("OpenWaitableTimer") || service.symbol=="ReleaseSemaphore")return invoke_sync_object(state,memory,service);
    if(service.symbol.starts_with("CM_") || service.symbol.starts_with("CMP_") || (service.family=="cfgmgr32.dll" && service.symbol.starts_with("Dev")) || service.family=="internal-devquery" || service.family=="internal-setup-wizard" || service.symbol.starts_with("SetupDi") || service.symbol.starts_with("SetupGetInf") || service.symbol.starts_with("SetupCopyOEMInf") ||
       service.symbol.starts_with("SetupUninstallOEMInf") || service.family=="newdev.dll")return invoke_device_configuration(state,memory,service);
    if(service.family=="wldap32.dll")return invoke_ldap(state,memory,service);
    if(service.family=="applejuice-pcap-host.dll")return invoke_pcap_file(state,memory,service);
    if(service.family=="applejuice-speech-host.dll"){
        std::uint32_t error=0;auto result=invoke_speech_host(state,memory,service,error);
        if(error)last_error_=error;
        return result;
    }
    // 沒有 Windows 錯誤回報（Dr. Watson）服務：回報 frrvErrNoDW，呼叫端照常走自己的崩潰處理。
    if(service.symbol=="ReportFault"){WindowsCall(state,memory,service).return_to(state,4);return std::nullopt;}
    const auto module_api=service.symbol;
    if(service.family=="applejuice-sqlite.dll"){
        if(module_api=="DatabaseCall")return invoke_sqlite_database(state,memory,service);
        const WindowsCall call(state,memory,service);
        int result=0;
        if(module_api=="HeapCall"){
            static_assert(sizeof(SqlHeapRequest)==24);
            const GuestAddress at{call(0)};
            std::array<std::uint8_t,sizeof(SqlHeapRequest)> bytes;
            memory.check(at,bytes.size(),Access::Write);
            memory.read(at,bytes);
            auto request=std::bit_cast<SqlHeapRequest>(bytes);
            result=applejuice_sqlite_heap(&request);
            if(!result)memory.write(at,std::bit_cast<decltype(bytes)>(request));
        }else if(module_api=="RandomSqlBytes")sqlite_random_bytes(memory,static_cast<int>(call(0)),call(1));
        else if(module_api=="QuerySqlLibrary")result=sqlite_library_info(memory,static_cast<unsigned>(call(0)),
            static_cast<int>(call(1)),call(2),call(3),static_cast<unsigned>(call(4)));
        else result=sqlite_format_field(memory,call(0),call(1),static_cast<unsigned>(call(2)),call(3)!=0);
        call.return_to(state,static_cast<std::uint32_t>(result));
        return std::nullopt;
    }
    if(service.family=="x3daudio1_0.dll" || service.family=="x3daudio1_7.dll"){
        const WindowsCall call(state,memory,service);
        call.return_to(state,x3daudio::invoke(memory,call,state,module_api=="X3DAudioInitialize",x86_));
        return std::nullopt;
    }
    if(module_api=="BluetoothSdpEnumAttributes" || module_api=="BluetoothSdpGetString"){
        state.rip=resolve("internal-bluetooth-sdp",module_api);return std::nullopt;
    }
    if(module_api.starts_with("BluetoothSdp")){const WindowsCall call(state,memory,service);call.return_to(state,bluetooth_sdp::invoke(memory,call,module_api,x86_));return std::nullopt;}
    if(module_api.starts_with("Bluetooth"))return invoke_bluetooth(state,memory,service);
    if(module_api=="GetFirmwareType"){
        const WindowsCall call(state,memory,service);
        if(!call(0)){last_error_=87;call.return_to(state,0);}
        else {memory.store(GuestAddress{call(0)},32,static_cast<std::uint32_t>(virtual_firmware::type));call.return_to(state,1);}
        return std::nullopt;
    }
    if(service.family=="dbgeng.dll"){
        // 沙箱沒有偵錯引擎與核心傾印分析；與 dbgeng 建立失敗時相同，清空輸出介面並回報 HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)。
        const WindowsCall call(state,memory,service);const auto out=call(module_api=="DebugCreate"?1:2);std::uint32_t status=0x80070032U;
        if(!out || (module_api=="DebugCreate" && !call(0)))status=0x80070057U;
        else {try{memory.store(GuestAddress{out},static_cast<std::uint8_t>(x86_?32:64),0);}catch(const MemoryFault&){status=0x80004003U;}}
        static bool reported=false;if(!reported){reported=true;std::fprintf(stderr,"[dbgeng] %.*s：未提供偵錯引擎\n",static_cast<int>(module_api.size()),module_api.data());}
        call.return_to(state,status);return std::nullopt;
    }
    if(service.family=="tbs.dll"){
        // 虛擬平台沒有 TPM：與未安裝 TPM 的 Windows 相同，參數檢查後回報 TBS_E_TPM_NOT_FOUND，不建立 TBS context。
        // 需要 TBS context 的入口（Submit／Cancel／Physical_Presence／Get_TCG_Log／Get_OwnerAuth／Context_Close）因此一律 TBS_E_INVALID_CONTEXT。
        const WindowsCall call(state,memory,service);std::uint32_t status=0x8028400fU;
        if(module_api=="Tbsi_GetDeviceInfo"){if(!call(1))status=0x80284002U;else if(static_cast<std::uint32_t>(call(0))<16)status=0x80284005U;}
        else if(module_api=="Tbsi_Context_Create"){if(!call(0) || !call(1))status=0x80284002U;else {try{memory.check(GuestAddress{call(1)},x86_?4:8,Access::Write);memory.store(GuestAddress{call(1)},static_cast<std::uint8_t>(x86_?32:64),0);}catch(const MemoryFault&){status=0x80284002U;}}}
        else if(module_api=="GetDeviceID" || module_api=="GetDeviceIDString"){
            // (pbWindowsAIK｜pszWindowsAIK, cb｜cch, pcbResult｜pcchResult, WINBOOL* pfProtectedByTPM)：裝置識別碼取自 TPM 的 Windows AIK，沒有 TPM 就沒有識別碼。
            if(!call(2))status=0x80284002U;
            else {try{memory.store(GuestAddress{call(2)},32,0);if(call(3))memory.store(GuestAddress{call(3)},32,0);}catch(const MemoryFault&){status=0x80284003U;}} // TBS_E_INVALID_OUTPUT_POINTER
        }
        else if(module_api=="Tbsi_Get_TCG_Log_Ex"){if(static_cast<std::uint32_t>(call(0))>5 || !call(2))status=0x80284002U;} // (logType＝TBS_TCGLOG_* 0～5, pbOutput, pcbOutput)：沒有 TPM 量測記錄
        else if(module_api=="Tbsi_Is_Tpm_Present")status=0; // WINBOOL：沒有 TPM
        else if(module_api=="Tbsi_Create_Windows_Key"){} // (TBS_HANDLE keyHandle)：沒有 TPM 可建立 Windows 金鑰
        else if(module_api!="Tbsi_Revoke_Attestation")status=0x80284004U;
        call.return_to(state,status);return std::nullopt;
    }
    if(module_api.find("FirmwareEnvironmentVariable")!=module_api.npos){
        // 與 kernel32 相同先以 RtlGUIDFromString 驗證命名空間；虛擬平台為傳統 BIOS，沒有 UEFI 變數服務，NtQuery/SetSystemEnvironmentValueEx 回報 STATUS_NOT_IMPLEMENTED。
        static_assert(virtual_firmware::type==virtual_firmware::Type::Bios,"UEFI 韌體需要變數存放區");
        const WindowsCall call(state,memory,service);const bool wide=module_api.ends_with('W');
        try{
            if(call(0))(void)(wide?read_utf16(memory,GuestAddress{call(0)}):ansi_to_utf16(read_ansi(memory,call(0))));
            const auto guid=call(1)?(wide?read_utf16(memory,GuestAddress{call(1)}):ansi_to_utf16(read_ansi(memory,call(1)))):std::u16string{};
            const auto hex=[](char16_t c){return (c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'f') || (c>=u'A' && c<=u'F');};
            bool valid=guid.size()==38 && guid.front()==u'{' && guid.back()==u'}';
            for(std::size_t i=1;valid && i<37;++i)valid=(i==9 || i==14 || i==19 || i==24)?guid[i]==u'-':hex(guid[i]);
            last_error_=valid?1U:87U;
        }catch(const MemoryFault&){last_error_=998;}
        call.return_to(state,0);return std::nullopt;
    }
    if(module_api=="GetSystemFirmwareTable" || module_api=="EnumSystemFirmwareTables"){
        const WindowsCall call(state,memory,service);const bool enumerate=module_api=="EnumSystemFirmwareTables";
        const auto provider=static_cast<std::uint32_t>(call(0));
        const auto buffer=call(enumerate?1:2);const auto capacity=static_cast<std::uint32_t>(call(enumerate?2:3));
        std::vector<std::uint8_t> bytes;
        if(const auto error=firmware_table(memory,provider,enumerate?std::nullopt:std::optional(static_cast<std::uint32_t>(call(1))),bytes)){
            last_error_=error;call.return_to(state,0);return std::nullopt;
        }
        if(buffer && capacity<bytes.size())last_error_=122;
        else {last_error_=0;if(buffer && !bytes.empty())memory.write(GuestAddress{buffer},bytes);}
        call.return_to(state,bytes.size());return std::nullopt;
    }
    if(module_api=="EnumProcesses" || module_api=="K32EnumProcesses"){
        const WindowsCall call(state,memory,service);std::uint32_t result=0,error=0;
        if(!call(2) || (static_cast<std::uint32_t>(call(1))>=4 && !call(0)))error=87;
        else {
            std::vector<std::uint32_t> ids;error=session_process_ids(ids);
            if(!error){
                const auto count=std::min<std::size_t>(ids.size(),static_cast<std::uint32_t>(call(1))/4);
                memory.check(GuestAddress{call(2)},4,Access::Write);memory.check(GuestAddress{call(0)},count*4,Access::Write);
                for(std::size_t n=0;n<count;++n)memory.store(GuestAddress{call(0)+n*4},32,ids[n]);
                memory.store(GuestAddress{call(2)},32,count*4);result=1;
            }
        }
        if(error)last_error_=error;call.return_to(state,result);return std::nullopt;
    }
    if(module_api=="ResolveDelayLoadedAPI")return invoke_resolve_delay_loaded(state,memory,service);
    if(module_api=="SetDefaultDllDirectories" || module_api=="AddDllDirectory" || module_api=="RemoveDllDirectory")return invoke_module(state,memory,service);
    if(module_api.starts_with("QueryFullProcessImageName") || module_api.starts_with("GetProcessImageFileName") || module_api.starts_with("K32") || module_api.starts_with("EnumProcessModules") || module_api.starts_with("GetModule") || module_api.starts_with("LoadLibrary") || module_api.starts_with("GetDllDirectory") || module_api.starts_with("SetDllDirectory") || module_api=="GetProcAddress" || module_api=="FreeLibrary" || module_api=="DisableThreadLibraryCalls")return invoke_module(state,memory,service);
    if (service.symbol == "qsort" || service.symbol == "bsearch" || service.symbol=="qsort_s" || service.symbol=="bsearch_s" ||
        service.symbol=="_lfind" || service.symbol=="_lfind_s" || service.symbol=="_lsearch" || service.symbol=="_lsearch_s") return start_sort(state, memory, service.symbol);
    if(service.family=="internal-stack-probe" && x86_){
        const auto sp=static_cast<std::uint32_t>(state.reg(Gpr::Rsp));
        const auto size=static_cast<std::uint32_t>(state.reg(Gpr::Rax));
        const auto resume=memory.load(GuestAddress{sp},32);
        auto cursor=sp+4U;
        for(auto remaining=size;remaining;){
            const auto chunk=std::min(remaining,4096U);
            cursor-=chunk;
            memory.load(GuestAddress{cursor},8);
            remaining-=chunk;
        }
        if(size)memory.store(GuestAddress{cursor-4U},32,resume);
        state.reg(Gpr::Rsp)=cursor;
        state.rip=GuestAddress{resume};
        return std::nullopt;
    }
    if(service.symbol=="__chkstk"){
        // x64 堆疊探測：呼叫端在配置區域框架前呼叫，進入時 RSP 為 16n（不是一般呼叫的 16n+8），也沒有 home area，
        // 因此不經 WindowsCall 的框架檢查。RAX 為配置大小，自回傳位址之上逐頁往下確認可寫；保留 RAX 與其他暫存器，
        // 只有 R10／R11 屬可破壞暫存器。範圍不可寫時照常產生存取違規。x86 的 _chkstk 會自行調整 ESP，語義不同。
        if(x86_)throw HostCallFault("__chkstk 只有 x64 語義");
        const auto size=state.reg(Gpr::Rax),top=state.reg(Gpr::Rsp)+8;
        if(size>top)throw HostCallFault("__chkstk 配置大小超過堆疊位址");
        for(auto page=(top-1)&~UINT64_C(4095);;page-=4096){
            memory.check(GuestAddress{std::max(page,top-size)},1,Access::Write);
            if(page<=top-size || page<4096)break;
        }
        state.rip=GuestAddress{memory.load(GuestAddress{state.reg(Gpr::Rsp)},64)};state.reg(Gpr::Rsp)+=8;
        return std::nullopt;
    }
    const WindowsCall arg(state, memory, service);
    const auto symbol = service.symbol;
    const auto dword = [&](unsigned i) { return static_cast<std::uint32_t>(arg(i)); };
    const auto sint = [&](unsigned i) { return std::bit_cast<std::int32_t>(dword(i)); };
    std::uint64_t result = 0;
    const auto fail = [&](unsigned error) { last_error_ = error; result = 0; };
#include "windows_package_dependency.inc"
    if(symbol=="GetCurrentApplicationUserModelId"){arg.return_to(state,arg(0)?15703U:87U);return std::nullopt;}
    if(symbol=="GetCurrentPackageInfo" || symbol=="GetCurrentPackageInfo2"){
        // 與同家族的身分查詢一致：普通 Win32 程序沒有 MSIX package graph。
        const unsigned shift=symbol.ends_with('2')?1U:0U;
        if(!arg(1+shift) || (shift && arg(1)>2)){arg.return_to(state,87);return std::nullopt;}
        if(!arg(2+shift) && memory.load(GuestAddress{arg(1+shift)},32)){arg.return_to(state,87);return std::nullopt;}
        memory.store(GuestAddress{arg(1+shift)},32,0);if(arg(3+shift))memory.store(GuestAddress{arg(3+shift)},32,0);
        arg.return_to(state,15700);return std::nullopt;
    }
    if(symbol=="GetCurrentPackageId" || symbol=="GetCurrentPackageFullName" || symbol=="GetCurrentPackageFamilyName" || symbol=="GetCurrentPackagePath"){
        // PE 執行環境沒有 MSIX 套件身分；此錯誤描述目前程序的實際身分狀態。
        arg.return_to(state,arg(0)?15700U:87U);return std::nullopt;
    }
    if(symbol=="GetCurrentPackagePath2"){
        // PackagePathType：Install、Mutable、Effective、MachineExternal、UserExternal、EffectiveExternal。
        arg.return_to(state,static_cast<std::uint32_t>(arg(0))>5 || !arg(1)?87U:15700U);return std::nullopt;
    }
    if(symbol=="PackageFamilyNameFromFullName" || symbol=="PackageNameAndPublisherIdFromFamilyName"){
        // 套件全名 Name_Version_Architecture_ResourceId_PublisherId；家族名 Name_PublisherId。只做字串語法，不需套件已安裝。
        const bool from_family=symbol=="PackageNameAndPublisherIdFromFamilyName";
        const auto name_ok=[](std::u16string_view part,std::size_t minimum,std::size_t maximum){
            if(part.size()<minimum || part.size()>maximum)return false;
            return std::all_of(part.begin(),part.end(),[](char16_t c){return (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z') || (c>=u'0' && c<=u'9') || c==u'.' || c==u'-';});
        };
        const auto publisher_ok=[](std::u16string_view part){
            if(part.size()!=13)return false;
            return std::all_of(part.begin(),part.end(),[](char16_t c){const auto l=c>=u'A' && c<=u'Z'?static_cast<char16_t>(c+32):c;return ((l>=u'a' && l<=u'z') && l!=u'i' && l!=u'l' && l!=u'o' && l!=u'u') || (l>=u'0' && l<=u'9');});
        };
        const auto version_ok=[](std::u16string_view part){
            unsigned fields=0;std::size_t at=0;
            while(at<=part.size()){
                const auto dot=part.find(u'.',at);const auto field=part.substr(at,dot==part.npos?part.npos:dot-at);
                if(field.empty() || field.size()>5)return false;std::uint32_t number=0;
                for(const auto c:field){if(c<u'0' || c>u'9')return false;number=number*10+static_cast<std::uint32_t>(c-u'0');}
                if(number>65535)return false;++fields;if(dot==part.npos)break;at=dot+1;
            }
            return fields==4;
        };
        const auto architecture_ok=[](std::u16string_view part){
            std::u16string lower(part);for(auto& c:lower)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
            return lower==u"x86" || lower==u"x64" || lower==u"arm" || lower==u"arm64" || lower==u"neutral" || lower==u"x86a64";
        };
        const auto put=[&](std::uint64_t length_pointer,std::uint64_t buffer,std::u16string_view text)->bool{
            const auto capacity=static_cast<std::uint32_t>(memory.load(GuestAddress{length_pointer},32));
            memory.store(GuestAddress{length_pointer},32,text.size()+1);
            return buffer && capacity>text.size();
        };
        const auto write=[&](std::uint64_t buffer,std::u16string_view text){
            for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{buffer+i*2},16,text[i]);memory.store(GuestAddress{buffer+text.size()*2},16,0);
        };
        try{
            if(!arg(0) || !arg(1) || (from_family && !arg(3))){arg.return_to(state,87);return std::nullopt;}
            const auto text=read_utf16(memory,GuestAddress{arg(0)},128);
            std::vector<std::u16string_view> parts;std::u16string_view view(text);
            for(std::size_t at=0;;){const auto bar=view.find(u'_',at);parts.push_back(view.substr(at,bar==view.npos?view.npos:bar-at));if(bar==view.npos)break;at=bar+1;}
            if(from_family){
                if(parts.size()!=2 || !name_ok(parts[0],3,50) || !publisher_ok(parts[1])){arg.return_to(state,87);return std::nullopt;}
                const bool name_fits=put(arg(1),arg(2),parts[0]),publisher_fits=put(arg(3),arg(4),parts[1]);
                if(!name_fits || !publisher_fits){arg.return_to(state,122);return std::nullopt;}
                write(arg(2),parts[0]);write(arg(4),parts[1]);arg.return_to(state,0);return std::nullopt;
            }
            if(parts.size()!=5 || !name_ok(parts[0],3,50) || !version_ok(parts[1]) || !architecture_ok(parts[2]) || (!parts[3].empty() && !name_ok(parts[3],1,30)) || !publisher_ok(parts[4])){
                arg.return_to(state,87);return std::nullopt;
            }
            std::u16string family_text(parts[0]);family_text+=u'_';family_text+=parts[4];
            if(!put(arg(1),arg(2),family_text)){arg.return_to(state,122);return std::nullopt;}
            write(arg(2),family_text);arg.return_to(state,0);return std::nullopt;
        }catch(const MemoryFault&){arg.return_to(state,87);return std::nullopt;}
    }
    if(symbol=="SHAutoComplete"){
        // 提供 HRESULT 入口；檔案／URL 自動完成尚未提供。
        arg.return_to(state,gui_.windows.contains(arg(0))?0x80004001U:0x80070057U);return std::nullopt;
    }
    if(symbol=="ExitWindowsEx" || symbol.starts_with("InitiateSystemShutdown") || symbol.starts_with("AbortSystemShutdown") ||
       symbol=="InitiateShutdownA" || symbol=="InitiateShutdownW")return invoke_shutdown(state,memory,service);
    const auto crt_fail = [&](unsigned error) { memory.store(GuestAddress{runtime_.errno_cell}, 32, error); result = UINT32_MAX; };
    if(symbol=="CreateNamedPipeA" || symbol=="CreateNamedPipeW" || symbol.find("Mailslot")!=symbol.npos) {
        return invoke_file_io(state,memory,service);
    }else if(symbol.find("NamedPipe")!=symbol.npos || symbol=="OpenFile" || symbol=="_lopen" || symbol=="_lcreat" || symbol=="_lclose" || symbol=="_lread" || symbol=="_hread" || symbol=="_lwrite" || symbol=="_hwrite" || symbol=="_llseek" || symbol=="CancelIo" || symbol=="CancelIoEx" || symbol=="LockFileEx" || symbol=="UnlockFileEx" || symbol=="LockFile" || symbol=="UnlockFile") {
        return invoke_file_io(state,memory,service);
    }else if(symbol=="RtlCaptureStackBackTrace" || symbol=="CaptureStackBackTrace" || symbol=="RtlGetCallersAddress" || symbol=="RtlWalkFrameChain") {
        const std::uint8_t width=x86_?32:64;const unsigned bytes=width/8;
        const bool callers=symbol=="RtlGetCallersAddress";
        // RtlWalkFrameChain(Callers, Count, Flags)：Flags 位元 8～15 為略過的框架數，位元 0（核心模式）不擷取；回傳擷取數。
        const bool chain=symbol=="RtlWalkFrameChain";
        // GetCallersAddress 取呼叫此 API 的函式之 caller／parent；與 CaptureStackBackTrace 共用實際展開。
        const auto capacity=callers?2U:chain?((dword(2)&1U) || !arg(0)?0U:std::min(dword(1),65535U)):std::min(dword(1),65535U);
        const auto skip=callers?1U:chain?(dword(2)>>8)&0xffU:dword(0);std::uint32_t hash=0;
        const auto output=[&](std::uint64_t index){return callers?arg(static_cast<unsigned>(index)):(chain?arg(0):arg(2))+index*bytes;};
        if(callers){memory.check(GuestAddress{arg(0)},bytes,Access::Write);memory.check(GuestAddress{arg(1)},bytes,Access::Write);}
        else if(capacity)memory.check(GuestAddress{chain?arg(0):arg(2)},std::uint64_t{capacity}*bytes,Access::Write);
        if(!callers && !chain && arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
        auto walk=state;walk.rip=GuestAddress{memory.load(GuestAddress{walk.reg(Gpr::Rsp)},width)};walk.reg(Gpr::Rsp)+=bytes;
        const auto teb=x86_?state.fs_base:state.gs_base;
        const auto low=memory.load(GuestAddress{teb+(x86_?8:16)},width),high=memory.load(GuestAddress{teb+(x86_?4:8)},width);
        // x86 使用有界 EBP chain；x64 使用映像的 unwind metadata。不掃描猜測返回位址。
        for(std::uint64_t index=0;result<capacity && index<std::uint64_t{skip}+capacity;++index) {
            if(walk.reg(Gpr::Rsp)<low || walk.reg(Gpr::Rsp)>=high || handles(walk.rip) || !module_image(walk.rip.value,true))break;
            try {memory.check(walk.rip,1,Access::Execute);}catch(const MemoryFault&) {break;}
            if(index>=skip) {memory.store(GuestAddress{output(result)},width,walk.rip.value);hash+=static_cast<std::uint32_t>(walk.rip.value);++result;}
            // 系統映像內的回呼／執行緒返回跳板是客體框架鏈的終點；其後是引擎框架，不再展開。
            if(callback_return_sites::is_site(x86_,walk.rip.value))break;
            try {
                const auto old_sp=walk.reg(Gpr::Rsp);
                if(x86_) {
                    const auto bp=walk.reg(Gpr::Rbp);
                    if(bp<old_sp || bp%4 || bp>high || high-bp<8)break;
                    walk.rip=GuestAddress{memory.load(GuestAddress{bp+4},32)};walk.reg(Gpr::Rsp)=bp+8;walk.reg(Gpr::Rbp)=memory.load(GuestAddress{bp},32);
                }else {
                    const auto* image=module_image(walk.rip.value,true);
                    walk=virtual_unwind(memory,*image,walk.rip.value,walk,0).caller;
                }
                if(walk.reg(Gpr::Rsp)<=old_sp)break;
            }catch(const MemoryFault&) {break;}catch(const HostCallFault&) {break;}
        }
        if(callers)while(result<capacity){memory.store(GuestAddress{output(result)},width,0);++result;}
        else if(!chain && arg(3))memory.store(GuestAddress{arg(3)},32,hash);
    }else if(symbol=="EncodePointer" || symbol=="DecodePointer" || symbol=="RtlEncodePointer" || symbol=="RtlDecodePointer" || symbol=="_encode_pointer" || symbol=="_decode_pointer" || symbol=="_encoded_null") {
        if(!runtime_.pointer_cookie) {
            std::array<std::uint8_t,8> bytes{};
            if(!random_bytes(bytes))throw HostCallFault("無法取得程序指標編碼金鑰");
            for(unsigned i=0;i<8;++i)runtime_.pointer_cookie|=static_cast<std::uint64_t>(bytes[i])<<(i*8);
            runtime_.pointer_cookie|=UINT64_C(0x8000000000000000);
        }
        const auto rotation=static_cast<int>(runtime_.pointer_cookie&63);
        const bool encode=symbol=="EncodePointer" || symbol=="RtlEncodePointer" || symbol=="_encode_pointer" || symbol=="_encoded_null";
        const auto value=symbol=="_encoded_null"?0:arg(0);
        if(x86_) {
            const auto cookie=static_cast<std::uint32_t>(runtime_.pointer_cookie);
            const auto pointer=static_cast<std::uint32_t>(value);
            result=encode?std::rotr(pointer^cookie,rotation&31):std::rotl(pointer,rotation&31)^cookie;
        } else result=encode?std::rotr(value^runtime_.pointer_cookie,rotation):std::rotl(value,rotation)^runtime_.pointer_cookie;
    }else if(symbol.starts_with("StrCmp") || symbol.starts_with("StrStr")){
        const bool wide=symbol.ends_with('W'),compare=symbol.starts_with("StrCmp");
        const bool logical=symbol=="StrCmpLogicalW";const bool ignore=logical || symbol.find('I')!=symbol.npos,bounded=symbol.find('N')!=symbol.npos;
        const auto decode=[](std::string_view bytes){const auto value=windows_nls_decode(bytes,process_ansi_codepage(),false);if(!value)throw HostCallFault("Shell 字串碼頁轉換失敗");return *value;};
        // N 比較沿用 CompareString 的明確長度契約；搜尋的 N 則限制匹配起點。
        const auto read=[&](std::uint64_t pointer,std::int32_t count){
            if(count<0)return wide?read_utf16(memory,GuestAddress{pointer}):decode(read_ansi(memory,pointer));
            if(static_cast<std::uint32_t>(count)>output_limit/(wide?2U:1U))throw HostCallFault("Shell 字串比較超過上限");
            if(wide){std::u16string text(static_cast<std::size_t>(count),0);for(std::size_t i=0;i<text.size();++i)text[i]=static_cast<char16_t>(memory.load(GuestAddress{pointer+i*2},16));return text;}
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(count));memory.read(GuestAddress{pointer},bytes);
            return decode(std::string_view(reinterpret_cast<const char*>(bytes.data()),bytes.size()));
        };
        if(compare){
            if(!arg(0) || !arg(1)){last_error_=87;result=static_cast<std::uint32_t>(-2);}
            else {
                const auto count=bounded?static_cast<std::int32_t>(arg(2)):-1;
                const auto compared=windows_nls_compare(read(arg(0),count),read(arg(1),count),0x409,(ignore?1U:0U)|(logical?8U:0U));
                if(compared)result=static_cast<std::uint32_t>(*compared);else {last_error_=87;result=static_cast<std::uint32_t>(-2);}
            }
        }else if(arg(0) && arg(1) && (!bounded || dword(2))){
            if(wide){
                const auto text=read_utf16(memory,GuestAddress{arg(0)}),pattern=read_utf16(memory,GuestAddress{arg(1)});
                const auto starts=bounded?std::min<std::size_t>(text.size(),dword(2)):text.size();
                if(!pattern.empty())for(std::size_t at=0;at<starts && pattern.size()<=text.size()-at;++at){
                    const auto candidate=std::u16string_view(text).substr(at,pattern.size());
                    const bool match=ignore?windows_nls_compare(candidate,pattern,0x409,1)==0:candidate==pattern;
                    if(match){result=arg(0)+at*2;break;}
                }
            }else {
                const auto text=read_ansi(memory,arg(0)),pattern=read_ansi(memory,arg(1));
                const auto decoded=decode(pattern);
                // 依程序 ACP 解碼；保留原始位元組位移，且不把多位元組字元中段當成起點。
                if(!pattern.empty())for(std::size_t at=0;at<text.size() && pattern.size()<=text.size()-at;){
                    const auto candidate=decode(std::string_view(text).substr(at,pattern.size()));
                    if(windows_nls_compare(candidate,decoded,0x409,ignore?1:0)==0){result=arg(0)+at;break;}
                    const auto tail=std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()+at),text.size()-at);
                    const auto character=windows_crt_decode(tail,process_ansi_codepage());at+=character.status==CrtDecodedCharacter::Status::Complete?character.bytes:1;
                }
            }
        }
    }else if(symbol.starts_with("PathFindNextComponent")){
        const bool wide=symbol.ends_with('W');const auto unit=wide?2U:1U;
        if(arg(0) && memory.load(GuestAddress{arg(0)},static_cast<std::uint8_t>(unit*8))){
            std::uint64_t at=0;
            for(;;++at){
                if(at>=output_limit/unit)throw HostCallFault("Shell 路徑超過上限");
                const auto value=memory.load(GuestAddress{arg(0)+at*unit},static_cast<std::uint8_t>(unit*8));
                if(!value)break;
                if(value=='\\'){
                    ++at;
                    if(memory.load(GuestAddress{arg(0)+at*unit},static_cast<std::uint8_t>(unit*8))=='\\')++at;
                    break;
                }
            }
            result=arg(0)+at*unit;
        }
    }else if(symbol.starts_with("PathGetCharType")){
        const auto ch=static_cast<unsigned>(arg(0))&(symbol.ends_with('W')?0xffffU:0xffU);
        result=path_character_type(ch);
    }else if(symbol.starts_with("StrTrim")){
        // 去掉前後屬於 pszTrimChars 的字元並就地前移；有移除任何字元才回 TRUE。
        const unsigned unit=symbol.ends_with('W')?2U:1U;const auto width=static_cast<std::uint8_t>(unit*8);
        if(arg(0) && arg(1)){
            std::vector<std::uint32_t> trim;for(std::uint64_t i=0;;++i){if(i>=65536)throw HostCallFault("StrTrim 字元集過長");const auto c=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+i*unit},width));if(!c)break;trim.push_back(c);}
            std::uint64_t length=0;while(memory.load(GuestAddress{arg(0)+length*unit},width)){if(++length>=(UINT64_C(1)<<24))throw HostCallFault("StrTrim 字串過長");}
            const auto in=[&](std::uint64_t i){return std::find(trim.begin(),trim.end(),static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+i*unit},width)))!=trim.end();};
            std::uint64_t first=0,last=length;while(first<length && in(first))++first;while(last>first && in(last-1))--last;
            if(first || last!=length){
                if(first)memory.move(GuestAddress{arg(0)},GuestAddress{arg(0)+first*unit},static_cast<std::size_t>((last-first)*unit));
                memory.store(GuestAddress{arg(0)+(last-first)*unit},width,0);result=1;
            }
        }
    }else if(symbol=="wcscmp" || symbol=="wcsncmp"){
        const auto count=symbol=="wcsncmp"?arg(2):output_limit/2;
        for(std::uint64_t i=0;i<count;++i){if(i>=output_limit/2)throw HostCallFault("寬字串比較超過上限");
            const auto left=memory.load(GuestAddress{arg(0)+i*2},16),right=memory.load(GuestAddress{arg(1)+i*2},16);
            if(left!=right){result=left<right?UINT32_MAX:1;break;}if(!left)break;
        }
    }else if(symbol=="wcsstr"){
        // CRT 寬字串不是 Win32 路徑：逐單位比對，保留提早命中及未映射頁面的故障契約。
        const auto next=[](std::uint64_t pointer){if(pointer>UINT64_MAX-2)throw MemoryFault(GuestAddress{pointer},Access::Read,2,"CRT 寬字串地址溢位");return pointer+2;};
        if(!memory.load(GuestAddress{arg(1)},16))result=arg(0);
        else for(auto start=arg(0);memory.load(GuestAddress{start},16);start=next(start)){
            auto left=start,right=arg(1);
            while(memory.load(GuestAddress{left},16)==memory.load(GuestAddress{right},16)){
                left=next(left);right=next(right);if(!memory.load(GuestAddress{right},16)){result=start;break;}
            }
            if(result || !memory.load(GuestAddress{left},16))break;
        }
    }else if(symbol=="wcschr" || symbol=="wcsrchr"){
        const auto character=static_cast<char16_t>(arg(1));
        for(auto at=arg(0);;at+=2){const auto value=memory.load(GuestAddress{at},16);
            if(value==character){result=at;if(symbol=="wcschr")break;}if(!value)break;
            if(at>UINT64_MAX-2)throw MemoryFault(GuestAddress{at},Access::Read,2,"CRT 寬字串地址溢位");
        }
    }else if(symbol.starts_with("GetUserName")){
        const bool wide=symbol.ends_with('W'),extended=symbol.starts_with("GetUserNameEx");const auto buffer=arg(extended?1:0),size=arg(extended?2:1);
        if(!size || (extended && !arg(0)))fail(87);
        else if(extended && arg(0)!=2)fail(1332); // 本機帳號只有 SAM compatible 名稱，沒有網域 DN／UPN。
        else {
            initialize_tokens();const auto& sid=runtime_.token_objects.at(effective_token_id()).user.sid;
            const auto account=security::resolve_account(sid,runtime_.token_objects.at(1).user.sid);
            if(!account){fail(1332);arg.return_to(state,result);return std::nullopt;}
            const auto value=utf8_to_utf16(extended && !account->domain.empty()?std::string(account->domain)+"\\"+std::string(account->name):std::string(account->name));
            const auto text=utf16_to_ansi(value);const auto count=(wide?value.size():text.size())+1;
            const auto capacity=memory.load(GuestAddress{size},32);memory.check(GuestAddress{size},4,Access::Write);
            if(!buffer || capacity<count){memory.store(GuestAddress{size},32,count);fail(extended?234:122);}
            else {if(wide)memory.write(GuestAddress{buffer},utf16_bytes(value));else {std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{buffer},bytes);}memory.store(GuestAddress{size},32,extended?count-1:count);result=1;}
        }
    }
    else if(symbol.starts_with("GetLocaleInfo"))return invoke_locale(state,memory,service);
    else if(symbol=="IsValidCodePage") result=dword(0)>3 && windows_nls_codepage(dword(0)).has_value();
    else if(symbol=="GetOEMCP") result=process_ansi_codepage();
    else if(symbol=="GetCPInfo" || symbol=="GetCPInfoExA" || symbol=="GetCPInfoExW") {
        const bool extended=symbol!="GetCPInfo",wide=symbol.ends_with('W');
        const auto page=dword(0)==2?10000U:resolve_ansi_alias(dword(0));
        const auto info=windows_nls_codepage(page);const auto output=arg(extended?2:1);
        if(!info || !output)fail(87);
        else if(extended && dword(1))fail(1004);
        else{
            std::vector<std::uint8_t> bytes(extended?(wide?544:284):20);bytes[0]=static_cast<std::uint8_t>(info->maximum_character_bytes);bytes[4]='?';
            unsigned at=6;bool valid=true;
            for(unsigned i=0;i<256;++i)if(info->lead[i]){const auto first=i;while(i+1<256 && info->lead[i+1])++i;if(at+2>18){valid=false;break;}bytes[at++]=static_cast<std::uint8_t>(first);bytes[at++]=static_cast<std::uint8_t>(i);}
            if(extended){
                // 日文碼頁的 UnicodeDefaultChar 是中點（U+30FB），與 c_932.nls 及 DBCS 位移表的無效尾隨位元組相同。
                const auto unicode=(page==65000 || page==65001)?0xfffdU:page==932?0x30fbU:0x3fU;bytes[18]=static_cast<std::uint8_t>(unicode&255);bytes[19]=static_cast<std::uint8_t>(unicode>>8);
                for(unsigned i=0;i<4;++i)bytes[20+i]=static_cast<std::uint8_t>(page>>(8*i));
                std::string name="Code page "+std::to_string(page);
                for(const auto& entry:std::array<std::pair<unsigned,const char*>,9>{{{65000,"UTF-7"},{65001,"Unicode (UTF-8)"},{1252,"Western European (Windows)"},{932,"Japanese (Shift-JIS)"},{936,"Chinese Simplified (GB2312)"},{949,"Korean"},{950,"Chinese Traditional (Big5)"},{437,"OEM United States"},{10000,"Western European (Mac)"}}})if(entry.first==page)name=std::to_string(page)+" ("+entry.second+")";
                for(std::size_t i=0;i<name.size() && i<259;++i)bytes[24+i*(wide?2:1)]=static_cast<std::uint8_t>(name[i]);
            }
            if(!valid)fail(87);else{memory.write(GuestAddress{output},bytes);result=1;}
        }
    }
    else if(symbol=="GetConsoleScreenBufferInfo")return invoke_console_control(state,memory,service);
    else if (symbol == "CommandLineToArgvW") {
        const std::uint8_t bits=x86_?32:64;const unsigned width=x86_?4:8;
        if(!arg(0) || !arg(1)){fail(87);arg.return_to(state,result);return std::nullopt;}
        const auto text = read_utf16(memory, GuestAddress{arg(0)});
        auto values = parse_windows_arguments(text);
        if (text.empty()) {
            const auto argv = memory.load(GuestAddress{runtime_.wargv_cell}, bits);
            const auto first = memory.load(GuestAddress{argv}, bits);
            values = {first ? read_utf16(memory, GuestAddress{first}) : std::u16string{}};
        } else if (text.front() == u' ' || text.front() == u'\t') values.insert(values.begin(), u"");
        memory.check(GuestAddress{arg(1)}, 4, Access::Write);
        std::size_t size = (values.size() + 1) * width;
        for (const auto& value : values) size += (value.size() + 1) * 2;
        result = allocate_heap(memory, size);
        if (!result) fail(8);
        else {
            auto cursor = result + (values.size() + 1) * width;
            for (std::size_t i = 0; i < values.size(); ++i) {
                memory.store(GuestAddress{result + i * width}, bits, cursor);
                const auto bytes = utf16_bytes(values[i]); memory.write(GuestAddress{cursor}, bytes); cursor += bytes.size();
            }
            memory.store(GuestAddress{result+values.size()*width},bits,0);
            runtime_.local_allocations.insert(result); memory.store(GuestAddress{arg(1)}, 32, values.size());
        }
    } else if (symbol.starts_with("Local") && (symbol!="LocalFree" || gui_.global_memory.contains(arg(0)))) {
        const auto target=symbol=="LocalAlloc"?"GlobalAlloc":symbol=="LocalReAlloc"?"LocalReAlloc":symbol=="LocalFree"?"GlobalFree":symbol=="LocalLock"?"GlobalLock":symbol=="LocalUnlock"?"GlobalUnlock":symbol=="LocalFlags"?"GlobalFlags":symbol=="LocalSize"?"GlobalSize":"GlobalHandle";
        return invoke_gui_extra(state,memory,{"kernel32.dll",target,service.arguments});
    } else if (symbol == "LocalFree") {
        if (!arg(0)) result = 0;
        else if (!runtime_.local_allocations.contains(arg(0)) || !free_heap(memory, arg(0), state)) {last_error_ = 6; result = arg(0);}
        else runtime_.local_allocations.erase(arg(0));
    } else if(symbol=="GetUserDefaultLocaleName" || symbol=="GetSystemDefaultLocaleName") {if(!arg(0) || sint(1)<=0)fail(87);else if(dword(1)<6)fail(122);else {memory.write(GuestAddress{arg(0)},utf16_bytes(u"en-US"));result=6;}}
    else if(symbol=="GetSystemDefaultLangID" || symbol=="GetUserDefaultLangID" || symbol=="GetUserDefaultUILanguage" || symbol=="GetSystemDefaultUILanguage" || symbol=="GetSystemDefaultLCID" || symbol=="GetUserDefaultLCID")result=0x409;
    else if (symbol == "SetFileApisToOEM" || symbol == "SetFileApisToANSI")runtime_.file_apis_ansi=symbol=="SetFileApisToANSI";
    else if(symbol=="AreFileApisANSI")result=runtime_.file_apis_ansi;
    else if(symbol=="GetLargePageMinimum")result=0; // 虛擬配置僅提供一般頁面，沒有 large-page pool。
    else if (symbol == "SetConsoleCtrlHandler") {
        if (!arg(0)) {runtime_.ignore_ctrl_c = dword(1) != 0; sync_console_interrupt_ignored(); result = 1;}
        else if (dword(1)) {
            memory.check(GuestAddress{arg(0)}, 1, Access::Execute);
            if (runtime_.console_handlers.size() >= 128) fail(8);
            else {runtime_.console_handlers.insert(runtime_.console_handlers.begin(), arg(0)); result = 1;}
        } else {
            const auto found = std::find(runtime_.console_handlers.begin(), runtime_.console_handlers.end(), arg(0));
            if (found == runtime_.console_handlers.end()) fail(87);
            else {runtime_.console_handlers.erase(found); result = 1;}
        }
    } else if (symbol == "ProcessPrng") {
        result=fill_random(memory,arg(0),arg(1))?1:0;
    } else if (symbol == "RtlGetCurrentPeb") result=peb_base_.value;
    else if (symbol == "NtCurrentTeb") result=threads_.items.at(threads_.current).teb; // 只有 x86 ntdll 匯出（builtin_export_aliases.hpp），等同讀 fs:[18h]
    else if (symbol == "GetProductInfo") {
        // 與虛擬 Windows 10 workstation 一致，不查詢宿主授權或版本。
        if(!arg(4))fail(87);
        else {memory.store(GuestAddress{arg(4)},32,0);if(dword(0)<6)fail(87);else {memory.store(GuestAddress{arg(4)},32,0x30);result=1;}}
    }
    else if(symbol=="IsOS"){
        // 與版本／產品及 IsWow64Process 共用同一個 Windows 10 Professional workstation 設定。
        // 此環境未啟用網域、Terminal Services、快速使用者切換或特殊裝置套件。
        result=dword(0)==1 || dword(0)==7 || dword(0)==8 || dword(0)==20 || (dword(0)==30 && x86_);
    }
    // GetVersion／GetVersionEx／VerifyVersionInfo 依主程式清單的相容版本（compat_version_）；ntdll 的 Rtl 版本維持真實版本。
    else if (symbol == "GetVersion") result=(compat_version_.build<<16)|(compat_version_.minor<<8)|compat_version_.major;
    else if (symbol == "RtlGetVersion" || symbol == "GetVersionExA" || symbol == "GetVersionExW") {
        const auto size=memory.load(GuestAddress{arg(0)},32);
        const bool ansi=symbol=="GetVersionExA", native=symbol=="RtlGetVersion";const auto base_size=ansi?148U:276U;
        if (size != base_size && size != base_size+8U) {if (native) result=0xc000000d;else fail(87);}
        else {
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));memory.write(GuestAddress{arg(0)},bytes);
            const auto version=native?CompatibilityVersion{windows_version_major,windows_version_minor,windows_version_build}:compat_version_;
            memory.store(GuestAddress{arg(0)},32,size);memory.store(GuestAddress{arg(0)+4},32,version.major);
            memory.store(GuestAddress{arg(0)+8},32,version.minor);
            memory.store(GuestAddress{arg(0)+12},32,version.build);memory.store(GuestAddress{arg(0)+16},32,2);
            if(size==base_size+8U){
                memory.store(GuestAddress{arg(0)+base_size+4U},16,memory.load(GuestAddress{X64ARM_SHARED_SUITE_MASK},32));
                memory.store(GuestAddress{arg(0)+base_size+6U},8,memory.load(GuestAddress{X64ARM_SHARED_PRODUCT_TYPE},32));
            }
            result=native?0:1;
        }
    } else if (symbol == "RtlGetNtVersionNumbers") {
        // checked/free build 標記在 build DWORD 高四位；此虛擬環境為 free build。
        for(unsigned i=0;i<3;++i)if(arg(i))memory.store(GuestAddress{arg(i)},32,i==0?windows_version_major:i==1?windows_version_minor:0xf0000000U|windows_version_build);
    } else if (symbol == "RtlGetDeviceFamilyInfoEnum" || symbol == "RtlConvertDeviceFamilyInfoToString") {
        // 裝置家族固定為 Windows.Desktop（DEVICEFAMILYINFOENUM_DESKTOP＝3）；裝置型態依宿主平台角色：有內建電池的行動機種為
        // Notebook（4），其餘為 Desktop（3）。UAP 資訊與 RtlGetVersion 同一版本，主.次.組建.修訂各 16 位元。
        const bool notebook=native_power_role().value_or(1)==2;
        if (symbol == "RtlGetDeviceFamilyInfoEnum") {
            if(arg(0))memory.store(GuestAddress{arg(0)},64,(std::uint64_t{windows_version_major}<<48)|(std::uint64_t{windows_version_minor}<<32)|(std::uint64_t{windows_version_build}<<16)|windows_version_revision);
            if(arg(1))memory.store(GuestAddress{arg(1)},32,3);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,notebook?4:3);
        } else {
            // 兩個緩衝區大小以位元組計（含結尾 NUL）；任一不足時回寫所需大小並回 STATUS_BUFFER_TOO_SMALL。
            if(!arg(0) || !arg(1)) result=0xc000000d;
            else {
                const std::u16string family=u"Windows.Desktop",form=notebook?u"Notebook":u"Desktop";
                const auto family_bytes=static_cast<std::uint32_t>((family.size()+1)*2),form_bytes=static_cast<std::uint32_t>((form.size()+1)*2);
                const auto family_room=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32)),form_room=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));
                memory.store(GuestAddress{arg(0)},32,family_bytes);memory.store(GuestAddress{arg(1)},32,form_bytes);
                if(family_room<family_bytes || form_room<form_bytes || !arg(2) || !arg(3)) result=0xc0000023;
                else {
                    const auto write=[&](std::uint64_t at,const std::u16string& text){for(std::size_t i=0;i<=text.size();++i)memory.store(GuestAddress{at+i*2},16,i<text.size()?text[i]:0);};
                    write(arg(2),family);write(arg(3),form);result=0;
                }
            }
        }
    } else if (symbol == "RegisterAppStateChangeNotification" || symbol == "RegisterAppConstrainedChangeNotification") {
        // 桌面程序維持執行狀態。兩種 PLM 通知各有自己的註冊型別，保存客體回呼與 context。
        if(!arg(0) || !arg(2)) result=87;
        else {
            const unsigned unit=x86_?4U:8U;
            memory.check(GuestAddress{arg(2)},unit,Access::Write);
            const auto block=allocate_heap(memory,unit*2U+1);
            if(!block) result=8;
            else {
                const auto bits=static_cast<std::uint8_t>(unit*8);
                memory.store(GuestAddress{block},bits,arg(0));
                memory.store(GuestAddress{block+unit},bits,arg(1));
                memory.store(GuestAddress{block+unit*2U},8,symbol=="RegisterAppConstrainedChangeNotification");
                try{
                    app_state_registrations_.insert(block);
                    memory.store(GuestAddress{arg(2)},bits,block);
                    result=0;
                }catch(const std::bad_alloc&){
                    app_state_registrations_.erase(block);
                    (void)free_heap(memory,block,state);
                    result=8;
                }
            }
        }
    } else if (symbol == "UnregisterAppStateChangeNotification" || symbol == "UnregisterAppConstrainedChangeNotification") {
        const auto handle=arg(0);
        const bool constrained=symbol=="UnregisterAppConstrainedChangeNotification";
        if(app_state_registrations_.contains(handle) && memory.load(GuestAddress{handle+(x86_?8U:16U)},8)==constrained){
            app_state_registrations_.erase(handle);
            (void)free_heap(memory,handle,state);
        }
    } else if (symbol == "GetIntegratedDisplaySize") {
        // 內建顯示器的對角線英吋數；桌上型主機（只有外接螢幕）依 Windows 回報找不到。
        if(!arg(0)) result=0x80070057U;
        else if(const auto inches=native_integrated_display_inches()){const auto bits=std::bit_cast<std::uint64_t>(*inches);memory.store(GuestAddress{arg(0)},64,bits);result=0;}
        else result=0x80070490U;
    } else if (symbol == "VerSetConditionMask") {
        // 每欄三位元；Windows 的多 bit 輸入只選最高有效欄，重複設定採 OR。
        result=arg(0);const auto types=dword(1)&0xffU;
        if(types) result|=(arg(2)&7U)<<(3U*(static_cast<unsigned>(std::bit_width(types))-1U));
    } else if (symbol == "VerifyVersionInfoA" || symbol == "VerifyVersionInfoW" || symbol == "RtlVerifyVersionInfo") {
        const bool native=symbol=="RtlVerifyVersionInfo", ansi=symbol=="VerifyVersionInfoA";
        const auto extra=ansi?148U:276U, types=dword(1);const auto mask=arg(2);
        std::uint32_t error=0;
        if(!arg(0) || !types || (types&~0xffU) || !mask || memory.load(GuestAddress{arg(0)},32)!=extra+8U)error=87;
        const auto condition=[&](unsigned index){return static_cast<unsigned>((mask>>(index*3U))&7U);};
        const auto compare=[](std::uint64_t actual,std::uint64_t wanted,unsigned op){
            switch(op){case 1:return actual==wanted;case 2:return actual>wanted;case 3:return actual>=wanted;
            case 4:return actual<wanted;case 5:return actual<=wanted;default:return false;}
        };
        // 與 GetVersionEx/RtlGetVersion 相同的虛擬 OS 設定；不從 macOS 版本推測。
        for(const unsigned index:{7U,6U,3U,2U}){
            if(error || !(types&(1U<<index)))continue;
            const auto op=condition(index);
            const auto offset=index==7?extra+6U:index==6?extra+4U:index==3?16U:12U;
            const auto wanted=memory.load(GuestAddress{arg(0)+offset},index==7?8:index==6?16:32);
            if(index==6){
                const auto present=memory.load(GuestAddress{X64ARM_SHARED_SUITE_MASK},32)&wanted;
                if(op!=6 && op!=7)error=87;
                else if(op==6?present!=wanted:(wanted && !present))error=1150;
            }
            else if(op<1 || op>5)error=87;
            else if(!compare(index==7?memory.load(GuestAddress{X64ARM_SHARED_PRODUCT_TYPE},32):index==3?2U:(native?windows_version_build:compat_version_.build),wanted,op))error=1150;
        }
        // major/minor/SP 是同一版本 tuple；不同的高階值決定結果，不再比較低階。
        unsigned direction=0;bool matches=true;
        for(const unsigned index:{1U,0U,5U,4U}){
            if(error || !(types&(1U<<index)))continue;
            const auto requested=condition(index);unsigned op=requested;
            if(requested<1 || requested>5){error=87;break;}
            if(!direction || direction==1)direction=requested;
            else if((direction==2 || direction==3) && requested>=4)op=direction;
            else if((direction==4 || direction==5) && (requested==2 || requested==3))op=direction;
            const auto offset=index==1?4U:index==0?8U:index==5?extra:extra+2U;
            const auto wanted=memory.load(GuestAddress{arg(0)+offset},index<=1?32:16);
            const std::uint64_t actual=index==1?(native?windows_version_major:compat_version_.major):index==0?(native?windows_version_minor:compat_version_.minor):0U;
            matches=compare(actual,wanted,op);
            if(actual!=wanted)break;
        }
        if(!error && !matches)error=1150;
        if(native)result=error==87?0xc000000dU:error?0xc0000059U:0U;
        else if(error)fail(error);else result=1;
    } else if (symbol == "GetSystemInfo" || symbol == "GetNativeSystemInfo") {
        // 內容與 worker 平行服務共用（windows_system_info_layout.hpp）。
        const auto info=system_info_bytes(x86_,symbol=="GetNativeSystemInfo",visible_processors(runtime_.processor_count,x86_).count(),user_address_limit()-1);
        memory.write(GuestAddress{arg(0)},std::span<const std::uint8_t>(info.bytes.data(),info.size));
    } else if (symbol.starts_with("GetSystemWow64Directory2") && static_cast<std::uint16_t>(arg(2))!=0x14cU) {
        // 64 位元客體 OS 只有 i386（IMAGE_FILE_MACHINE_I386）的 WOW64 目錄；其他機器類型沒有對應的 WOW64 子系統。
        fail(87);
    } else if (symbol.starts_with("GetSystemDirectory") || symbol.starts_with("GetSystemWow64Directory") || symbol.starts_with("GetWindowsDirectory") || symbol.starts_with("GetSystemWindowsDirectory")) {
        // 與 GetNativeSystemInfo／IsWow64Process 共用 64 位元客體 OS 設定及既有目錄／緩衝區規則。
        const auto text=utf16_to_utf8(symbol.starts_with("GetSystemWow64Directory") ? windows_wow64_directory : symbol.starts_with("GetSystemDirectory") ? windows_system_directory : windows_directory);
        result=text.size()+1;
        if (dword(1)>=result) {
            if (symbol.back()=='W') memory.write(GuestAddress{arg(0)},utf16_bytes(utf8_to_utf16(text)));
            else {std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{arg(0)},bytes);}
            --result;
        }
    } else if (symbol == "WerGetFlags") {
        // 只能查詢目前程序（x86／x64 的虛擬控制代碼或指向本程序的控制代碼）。
        if (!current_process_handle(arg(0))) result=0x80070006;else if (!arg(1)) result=0x80070057;else memory.store(GuestAddress{arg(1)},32,runtime_.wer_flags);
    } else if (symbol == "WerSetFlags") {
        if (dword(0)&~0xffU) result=0x80070057;else runtime_.wer_flags=dword(0);
    } else if(symbol=="PowerGetActiveScheme") {
        return invoke_power(state,memory,service);
    } else if(symbol=="CallNtPowerInformation")return invoke_power(state,memory,service);
    else if(symbol=="UuidToStringA" || symbol=="UuidToStringW") {
        const bool wide=symbol.ends_with('W');const std::uint8_t width=x86_?32:64;
        memory.check(GuestAddress{arg(1)},width/8,Access::Write);
        std::string text;static constexpr char hex[]="0123456789abcdef";
        for(const unsigned offset:std::array<unsigned,16>{3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15}){
            if(text.size()==8 || text.size()==13 || text.size()==18 || text.size()==23)text+='-';
            const auto byte=arg(0)?memory.load(GuestAddress{arg(0)+offset},8):0;text+=hex[byte>>4];text+=hex[byte&15];
        }
        const auto pointer=allocate_heap(memory,wide?74:37);
        if(!pointer)result=14;
        else {
            if(wide)memory.write(GuestAddress{pointer},utf16_bytes(utf8_to_utf16(text)));
            else {text.push_back(0);memory.write(GuestAddress{pointer},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));}
            memory.store(GuestAddress{arg(1)},width,pointer);
        }
    } else if(symbol=="RpcStringFreeA" || symbol=="RpcStringFreeW") {
        const std::uint8_t width=x86_?32:64;memory.check(GuestAddress{arg(0)},width/8,Access::Write);
        if(!free_heap(memory,memory.load(GuestAddress{arg(0)},width),state))result=87;
        else memory.store(GuestAddress{arg(0)},width,0);
    } else if(symbol=="UuidCreateSequential") {
        // 第 1 版（時間式）UUID：60 位元 100ns 時間自 1582-10-15 起算，同一程序內單調遞增；不暴露宿主網卡位址，
        // 節點改用程序內固定的隨機值並設群播位元，依文件回 RPC_S_UUID_LOCAL_ONLY（1824）。
        static std::uint64_t last_time=0;static std::uint16_t clock_sequence=0;static std::array<std::uint8_t,6> node{};static bool seeded=false;
        memory.check(GuestAddress{arg(0)},16,Access::Write);
        if(!seeded){std::random_device device;for(auto& b:node)b=static_cast<std::uint8_t>(device());node[0]|=1;clock_sequence=static_cast<std::uint16_t>(device()&0x3fffU);seeded=true;}
        auto now=runtime_.system_filetime()+UINT64_C(0x0146bf33e42c000);if(now<=last_time)now=last_time+1;last_time=now;
        memory.store(GuestAddress{arg(0)},32,static_cast<std::uint32_t>(now));memory.store(GuestAddress{arg(0)+4},16,static_cast<std::uint16_t>(now>>32));
        memory.store(GuestAddress{arg(0)+6},16,static_cast<std::uint16_t>(((now>>48)&0x0fffU)|0x1000U));
        memory.store(GuestAddress{arg(0)+8},8,static_cast<std::uint8_t>((clock_sequence>>8)|0x80U));memory.store(GuestAddress{arg(0)+9},8,static_cast<std::uint8_t>(clock_sequence));
        for(unsigned i=0;i<6;++i)memory.store(GuestAddress{arg(0)+10+i},8,node[i]);
        result=1824;
    } else if(symbol=="OleBuildVersion" || symbol=="CoBuildVersion") {
        result=X64ARM_OLE_BUILD_VERSION;
    } else if(symbol=="CoFileTimeNow") {
        if(!arg(0))result=0x80070057U;else {memory.store(GuestAddress{arg(0)},64,runtime_.system_filetime());result=0;}
    } else if(symbol=="CoGetCurrentProcess") {
        // 每個執行緒第一次呼叫時從程序內遞增序號取得，之後固定；不會因執行緒 ID 重用而重複。
        static std::uint32_t next=0;auto& token=threads_.items.at(threads_.current).com_process_token;if(!token)token=++next;result=token;
    } else if(symbol=="UuidCreate" || symbol=="CoCreateGuid") {
        memory.check(GuestAddress{arg(0)},16,Access::Write);
        if(!fill_random(memory,arg(0),16))result=symbol=="UuidCreate"?14U:0x8007000eU;
        else {
            memory.store(GuestAddress{arg(0)+7},8,(memory.load(GuestAddress{arg(0)+7},8)&15)|64);
            memory.store(GuestAddress{arg(0)+8},8,(memory.load(GuestAddress{arg(0)+8},8)&63)|128);
        }
    } else if(symbol=="SetHandleCount")result=dword(0); // NT 系統不使用 DOS handle table 限制。
    else if(symbol=="DelayLoadFailureHook"){
        // 沒有可代替失敗匯入的系統 stub：與 Windows 相同回 NULL 並設 ERROR_PROC_NOT_FOUND，由延遲載入協助函式回報失敗。
        last_error_=127;result=0;
    }
    else if(symbol=="GetThreadErrorMode" || symbol=="SetThreadErrorMode"){
        auto& mode=threads_.items.at(threads_.current).error_mode;
        if(symbol=="GetThreadErrorMode")result=mode.value_or(runtime_.error_mode);
        else if(dword(0)&~0x8003U)fail(87);
        else {if(arg(1))memory.store(GuestAddress{arg(1)},32,mode.value_or(runtime_.error_mode));mode=dword(0);result=1;}
    }
    else if (symbol == "GetErrorMode" || symbol == "SetErrorMode") {result=runtime_.error_mode;if (symbol=="SetErrorMode") runtime_.error_mode=dword(0);}
    else if(symbol=="_getdrive"){
        const auto& path=runtime_.current_directory;const auto drive=path.empty()?0:windows_path_upper(path[0]);
        result=path.size()>=2 && path[1]==u':' && drive>=u'A' && drive<=u'Z'?static_cast<unsigned>(drive-u'A'+1):0U;
    }
    else if (symbol == "_getcwd" || symbol == "_wgetcwd" || symbol.find("getdcwd")!=symbol.npos || symbol == "_fullpath" || symbol == "_wfullpath" || symbol.starts_with("GetFullPathName") || symbol.starts_with("GetCurrentDirectory")) {
        const bool crt = symbol.front() == '_', drive_query=symbol.find("getdcwd")!=symbol.npos;
        const bool current = drive_query || symbol.ends_with("getcwd") || symbol.starts_with("GetCurrentDirectory");
        const bool wide = symbol.starts_with("_w") || symbol.back() == 'W';
        auto destination=crt?arg(drive_query?1:0):arg(current?1:2);
        const auto capacity=crt?(current?dword(drive_query?2:1):arg(2)):dword(current?0:1);
        const auto drive=drive_query?static_cast<std::int32_t>(arg(0)):0;
        const auto invalid=[&](unsigned code,unsigned dos)->std::optional<std::uint32_t>{
            memory.store(GuestAddress{runtime_.errno_cell},32,code);memory.store(GuestAddress{crt_os_error::cell(runtime_.errno_cell)},32,dos);
            if(current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,0);return std::nullopt;
            }
            return 0xc0000409U;
        };
        if(crt && ((current && static_cast<std::int32_t>(capacity)<0) || (destination && !capacity)))return invalid(22,0);
        if(drive_query && (drive<0 || drive>26 || (drive && filesystem_.information(std::string(1,static_cast<char>('A'+drive-1))+":/").error)))
            return invalid(13,15);
        const auto pointer = current ? 0 : crt ? arg(1) : arg(0);
        const bool utf8=service.family=="ucrtbase.dll" && current_crt_locale(state,memory).categories[2].codepage==65001;
        std::u16string path;bool device=false;
        bool current_buffer=current;
        try {
            std::u16string input;
            if(pointer){
                if(wide)input=read_utf16(memory,GuestAddress{pointer});
                else {const auto raw=read_ansi(memory,pointer);input=utf8?utf8_to_utf16_lossy(raw):ansi_to_utf16(raw);}
            }
            current_buffer=current || (crt && input.empty());
            if(drive_query && drive)path=full_windows_environment_path(std::u16string{static_cast<char16_t>(u'A'+drive-1),u':'},runtime_.current_directory,runtime_.environment);
            else if(current_buffer)path=runtime_.current_directory;
            else {
                device=windows_dos_device(input)!=0;
                path=full_windows_environment_path(std::move(input),runtime_.current_directory,runtime_.environment);
            }
        }
        catch (const std::invalid_argument&) { if (crt) { memory.store(GuestAddress{runtime_.errno_cell}, 32, 22); result = 0; } else fail(123); arg.return_to(state, result); return std::nullopt; }
        std::vector<std::uint8_t> bytes;
        if (wide) bytes = utf16_bytes(path);
        else { const auto text=utf8?utf16_to_utf8(path):utf16_to_ansi(path); bytes.assign(text.begin(), text.end()); bytes.push_back(0); }
        const auto count = bytes.size() / (wide ? 2U : 1U);
        if (crt && !destination) {
            // NULL buffer 至少配置要求的字元數；不足以容納路徑時擴大，沿用 CRT heap／free。
            const auto requested=current_buffer?std::min<std::uint64_t>(capacity,INT32_MAX)*(wide?2U:1U):bytes.size();
            destination = allocate_heap(memory, std::max<std::uint64_t>(bytes.size(),requested));
            if (!destination) { memory.store(GuestAddress{runtime_.errno_cell}, 32, 12); result = 0; }
            else { memory.write(GuestAddress{destination}, bytes); result = destination; }
        } else if (capacity < count || !destination) {
            if (crt) { memory.store(GuestAddress{runtime_.errno_cell}, 32, 34); if(current_buffer)memory.store(GuestAddress{crt_os_error::cell(runtime_.errno_cell)},32,122);result = 0; }
            else result = count;
        } else {
            if (!crt && !current && arg(3)) memory.check(GuestAddress{arg(3)}, x86_?4:8, Access::Write);
            memory.write(GuestAddress{destination}, bytes); result = crt ? destination : count - 1;
            if (!crt && !current && arg(3)) {
                const auto part=windows_path_file_part(path,device);
                const auto offset=part==path.npos?0:wide?part*2:utf16_to_ansi(path.substr(0,part)).size();
                memory.store(GuestAddress{arg(3)},x86_?32:64,part==path.npos?0:destination+offset);
            }
        }
    } else if (symbol == "DuplicateHandle") {
#include "windows_wait_completion_duplicate.inc"
#include "windows_debug_duplicate.inc"
        if(bluetooth_handle(arg(1)) && current_process_handle(arg(0)))return duplicate_bluetooth(state,memory,service);
        if(power_requests_.contains(arg(1)) && current_process_handle(arg(0)) && (!arg(2) || current_process_handle(arg(2))))return invoke_power(state,memory,service);
        if(job_handle(arg(1)) && current_process_handle(arg(0)) && current_process_handle(arg(2)))return invoke_job(state,memory,service);
        if(transaction_handle(arg(1)) && current_process_handle(arg(0)) && arg(2) && current_process_handle(arg(2))){
            if(dword(6)&~3U)fail(87);else if(!arg(3))fail(87);
            else {memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);const auto copy=duplicate_transaction(arg(1));runtime_.handle_flags[copy]=arg(5)?1:0;
                memory.store(GuestAddress{arg(3)},x86_?32:64,copy);if(dword(6)&1U){(void)close_transaction(arg(1));runtime_.handle_flags.erase(arg(1));}result=1;}
            arg.return_to(state,result);return std::nullopt;
        }
        if(!current_process_handle(arg(0)) || (arg(2) && !current_process_handle(arg(2))))return duplicate_remote_handle(state,memory,service);
#include "windows_directory_duplicate.inc"
        if(const auto source=arg(1);source>=0x100 && source<=0x102 && standard_open_[source-0x100]){
            // 標準串流以 0x100～0x102 代表宿主即時描述元（CRT fd 0～2 共用同一狀態）。同程序複本沿用同一串流值並
            // 增加參照數，寫入、型別與重新導向保持一致；跨程序仍由 duplicate_remote_handle 以描述元傳遞。
            const auto stream=static_cast<unsigned>(source-0x100);const bool close_source=(dword(6)&1U)!=0;
            if(!current_process_handle(arg(0),0x40) || (arg(2) && !current_process_handle(arg(2),0x40)))fail(5);
            else if(dword(6)&~3U)fail(87);
            else if(close_source && (runtime_.handle_flags[source]&2U))fail(5);
            else if(!arg(2)){
                if(!close_source)fail(87);
                else {if(standard_duplicates_[stream])--standard_duplicates_[stream];else standard_open_[stream]=false;result=1;}
            }else if(!arg(3))fail(87);
            else{
                memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);memory.store(GuestAddress{arg(3)},x86_?32:64,source);
                if(!close_source)++standard_duplicates_[stream];
                if(arg(5))runtime_.handle_flags[source]|=1U;
                result=1;
            }
            arg.return_to(state,result);return std::nullopt;
        }
        if(const auto event=runtime_.wait_objects.find(arg(1));event!=runtime_.wait_objects.end() && (event->second.kind==WaitObject::Kind::Event || event->second.kind==WaitObject::Kind::MemoryResource || event->second.kind==WaitObject::Kind::Mutex)){
            std::uint32_t access=event->second.access,access_error=0;
            if(!(dword(6)&2U)){try{initialize_tokens();const auto mutex=event->second.kind==WaitObject::Kind::Mutex;const auto all=mutex?0x1f0001U:0x1f0003U;const security::AccessMapping mapping{0x20001U,mutex?0x20001U:0x20002U,0x120000U,all};const auto descriptor=mutex?(runtime_.mutex_objects.at(event->second.mutex).shared?shared_object_security(runtime_.mutex_objects.at(event->second.mutex).shared->descriptor()):runtime_.mutex_objects.at(event->second.mutex).security_descriptor):(event->second.shared_event?shared_object_security(event->second.shared_event->descriptor()):event->second.security_descriptor);access=security::duplicate_object_access(runtime_.token_objects.at(effective_token_id()),security::parse_relative_descriptor(descriptor),access,dword(4),mapping);}catch(const SecurityDescriptorError& failure){access_error=failure.code;}}
            if(event->second.kind==WaitObject::Kind::MemoryResource && (access&~0x100001U))access_error=5;
            const bool exclusive=event->second.shared_event && event->second.shared_event->exclusive();
            const bool exclusive_request=service.family=="internal-nt-event" && (dword(7)&0x20U);
            if(exclusive && !exclusive_request)access_error=5;
            else if(exclusive_request && (!exclusive || arg(5)))access_error=87;
            const auto source=arg(1);const bool close_source=(dword(6)&1U) && current_process_handle(arg(0),0x40) && !(runtime_.handle_flags[source]&2U);
            const auto close=[&]{if(close_source)(void)close_wait_object(source);};struct Cleanup{const decltype(close)& action;~Cleanup(){action();}} cleanup{close};
            if(!current_process_handle(arg(0),0x40) || (arg(2) && !current_process_handle(arg(2),0x40)))fail(5);
            else if(dword(6)&~3U)fail(87);
            else if((dword(6)&1U) && !close_source)fail(5);
            else if(!arg(2)){if(close_source)result=1;else fail(87);}
            else if(!arg(3))fail(87);
            else if(access_error)fail(access_error);
            else {memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);InheritedHandle item;const auto error=exclusive?0U:export_transfer_handle(arg(1),item);
                if(error)fail(error);else {const auto handle=runtime_.allocate_wait_handle();auto copy=event->second;copy.access=access;runtime_.wait_objects.emplace(handle,std::move(copy));runtime_.handle_flags[handle]=arg(5)?1:0;memory.store(GuestAddress{arg(3)},x86_?32:64,handle);result=1;}}
            arg.return_to(state,result);return std::nullopt;
        }
        if(mapping_handle(arg(1)))return invoke_mapping(state,memory,service);
        if(const auto source_object=runtime_.wait_objects.find(arg(1));source_object!=runtime_.wait_objects.end() && source_object->second.identity){
            const auto source_handle=arg(1);
            const bool close_source=(dword(6)&1U)!=0 && !(runtime_.handle_flags[source_handle]&2U);
            const auto close=[&]{if(close_source)(void)close_wait_object(source_handle);};
            struct CloseSource {const decltype(close)& action;~CloseSource(){action();}} cleanup{close};
            if(!current_process_handle(arg(0),0x40) || (arg(2) && !current_process_handle(arg(2),0x40)))fail(5);
            else if((dword(6)&1U) && !close_source)fail(5);
            else if((dword(6)&~3U) || (!arg(2) && !close_source))fail(87);
            else if(!arg(2))result=1;
            else if((dword(6)&~3U) || !arg(3))fail(87);
            else if(!(dword(6)&2U) && (dword(4)&~source_object->second.access))fail(5);
            else if(runtime_.wait_objects.size()>=process_handle_limit)fail(8);
            else {
                memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);const auto handle=runtime_.allocate_wait_handle();auto copy=source_object->second;if(!(dword(6)&2U))copy.access=dword(4);
                try {runtime_.wait_objects.emplace(handle,std::move(copy));runtime_.handle_flags[handle]=arg(5)?1:0;memory.store(GuestAddress{arg(3)},x86_?32:64,handle);}
                catch(...) {runtime_.wait_objects.erase(handle);runtime_.handle_flags.erase(handle);throw;}
                result=1;
            }
            arg.return_to(state,result);return std::nullopt;
        }
        if(arg(1)==(x86_?UINT32_MAX:UINT64_MAX) || process_signaled(arg(1)).has_value())return invoke_process(state,memory,service);
        if(const auto file=files_.find(arg(1));file!=files_.end()) {
            const auto source_handle=arg(1),object=file->second.object;const bool close_source=(dword(6)&1U)!=0;std::uint64_t duplicated=0;
            const auto close=[&] {
                if(!close_source || arg(0)!=(x86_?UINT32_MAX:UINT64_MAX) || (runtime_.handle_flags[source_handle]&2U))return;
                // 擱置中的裝置要求（例如 HTTP 要求佇列）：建立了複本時改由複本承接（同一個裝置物件）；否則與 CloseHandle 相同，
                // 同一物件還有其他 handle 就移交，最後一個 handle 才以 ERROR_OPERATION_ABORTED 完成。
                try{release_device_requests(memory,source_handle,duplicated);}catch(...){}
                files_.erase(source_handle);runtime_.handle_flags.erase(source_handle);
                if(std::none_of(files_.begin(),files_.end(),[&](const auto& entry){return entry.second.object==object;}))runtime_.win_file_positions.erase(object);
            };
            struct CloseSource {const decltype(close)& action;~CloseSource(){action();}} cleanup{close};
            if(arg(0)!=(x86_?UINT32_MAX:UINT64_MAX) || (arg(2)!=(x86_?UINT32_MAX:UINT64_MAX) && !(close_source && !arg(2))))fail(6);
            else if(dword(6)&~3U)fail(87);
            else if(close_source && (runtime_.handle_flags[source_handle]&2U))fail(5);
            else if(!arg(2))result=1;
            else if(!(dword(6)&2U) && (security::mapped_access(dword(4),{0x120089U,0x120116U,0x1200a0U,0x1f01ffU})&~security::mapped_access(file->second.access,{0x120089U,0x120116U,0x1200a0U,0x1f01ffU})))fail(5);
            else if(!file_table_has_room(files_.size()))fail(8);
            else {
                if(arg(3))memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
                const auto handle=runtime_.allocate_wait_handle();
                try {
                    auto duplicate=file->second;if(!(dword(6)&2U))duplicate.access=security::mapped_access(dword(4),{0x120089U,0x120116U,0x1200a0U,0x1f01ffU});
                    runtime_.handle_flags.emplace(handle,dword(5)?1U:0U);files_.emplace(handle,std::move(duplicate));
                    if(arg(3))memory.store(GuestAddress{arg(3)},x86_?32:64,handle);result=1;duplicated=handle;
                } catch(const std::bad_alloc&) {runtime_.handle_flags.erase(handle);files_.erase(handle);fail(8);}
            }
            arg.return_to(state,result);return std::nullopt;
        }
        const auto source = thread_id(arg(1));
        const auto token=runtime_.token_handles.find(arg(1));
        if(!current_process_handle(arg(0),0x40) || !current_process_handle(arg(2),0x40) || (!source && token==runtime_.token_handles.end()))fail(6);
        else if ((dword(6) & ~3U) || !arg(3)) fail(87);
        else if(!(dword(6)&2U) && (dword(4)&~(token!=runtime_.token_handles.end()?token->second:thread_access(arg(1)))))fail(5);
        else if((dword(6)&1U) && (runtime_.handle_flags[arg(1)]&2U))fail(5);
        else if (runtime_.process_thread_handles.size() >= 1024) fail(8);
        else {
            memory.check(GuestAddress{arg(3)}, x86_?4:8, Access::Write);
            const auto handle = runtime_.allocate_wait_handle();
            if(token!=runtime_.token_handles.end()){runtime_.token_handles.emplace(handle,(dword(6)&2U)?token->second:dword(4));runtime_.token_handle_objects[handle]=runtime_.token_handle_objects.at(arg(1));runtime_.handle_flags[handle]=dword(5)?1:0;}
            else {runtime_.process_thread_handles.emplace(handle, std::pair{source, dword(5) != 0});runtime_.thread_handle_access[handle]=(dword(6)&2U)?thread_access(arg(1)):dword(4);runtime_.handle_flags[handle]=dword(5)?1:0;}
            memory.store(GuestAddress{arg(3)}, x86_?32:64, handle);
            if (dword(6) & 1){runtime_.process_thread_handles.erase(arg(1));runtime_.thread_handle_access.erase(arg(1));runtime_.token_handles.erase(arg(1));runtime_.token_handle_objects.erase(arg(1));runtime_.handle_flags.erase(arg(1));}result = 1;
        }
    } else if(symbol=="GetThreadPriorityBoost" || symbol=="SetThreadPriorityBoost"){
        const auto id=thread_id(arg(0));const bool query=symbol=="GetThreadPriorityBoost";
        if(!id)fail(6);
        else if(!(thread_access(arg(0))&(query?0x840U:0x420U)))fail(5);
        else if(query && !arg(1))fail(87);
        else {auto& thread=threads_.items.at(id);
            if(query)memory.store(GuestAddress{arg(1)},32,thread.priority_boost_disabled?1:0);
            else {thread.priority_boost_disabled=dword(1)!=0;if(thread.priority_boost_disabled)thread.dynamic_priority_boost=0;}
            result=1;
        }
    } else if (symbol == "GetThreadPriority" || symbol == "SetThreadPriority") {
        const auto id = thread_id(arg(0));
        if (!id) { fail(6); if (symbol == "GetThreadPriority") result = INT32_MAX; }
        else if(!(thread_access(arg(0))&(symbol=="GetThreadPriority"?0x840U:0x420U))){fail(5);if(symbol=="GetThreadPriority")result=INT32_MAX;}
        else if (symbol == "GetThreadPriority") result = static_cast<std::uint32_t>(threads_.items.at(id).priority);
        else if ((sint(1) < -2 || sint(1) > 2) && sint(1) != -15 && sint(1) != 15) fail(87);
        else {
            auto &priority = threads_.items.at(id).priority;
            const auto previous = std::exchange(priority, sint(1));
            if (previous != priority && processes_)
                detail::bump_process_snapshot(*processes_); // 其他程序的執行緒快照含優先順序
            result = 1;
        }
    } else if (symbol == "_lock_file" || symbol == "_unlock_file" || symbol=="_lock" || symbol=="_unlock" || symbol=="_lock_locales" || symbol=="_unlock_locales") {
        const bool locale=symbol=="_lock_locales" || symbol=="_unlock_locales";
        if(locale && guest_locale_lock_state_.value){
            // 客體快速路徑啟用時，狀態格是唯一事實來源；此處處理競爭、遞迴上限與有等待者的釋放。
            const GuestAddress owner_cell=guest_locale_lock_state_,recursion_cell{owner_cell.value+4},waiter_cell{owner_cell.value+8};
            const auto self=thread_identifier(threads_.current);
            const auto owner=static_cast<std::uint32_t>(memory.load(owner_cell,32));
            const auto recursion=static_cast<std::uint32_t>(memory.load(recursion_cell,32));
            if(!self)throw HostCallFault("執行緒缺少公開識別碼");
            if(symbol=="_unlock_locales"){
                if(owner!=self || !recursion)throw HostCallFault("執行緒未持有 CRT lock");
                memory.store(recursion_cell,32,recursion-1);if(recursion==1)memory.store(owner_cell,32,0);
                // 有等待者時立刻交棒（比照 LeaveCriticalSection）：worker 本地完成無競爭的取得／釋放後，協調者不一定再經過完整排程，
                // 只靠下一次 wake_threads 解析會讓等待者無限期停住（Zestiria 啟動偶發 0 幀、CPU 閒置）。
                if(recursion==1 && memory.load(waiter_cell,32))resolve_thread_waits(memory);
            }else if(!owner || owner==self){
                if(recursion==UINT32_MAX)throw HostCallFault("CRT lock 遞迴過深");
                memory.store(owner_cell,32,self);memory.store(recursion_cell,32,owner?recursion+1:1);
            }else{
                memory.store(waiter_cell,32,memory.load(waiter_cell,32)+1);
                auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};
                thread.wait.kind=ThreadWaitKind::CrtLock;thread.wait.handles={UINT64_MAX};
                schedule(state,memory);return std::nullopt;
            }
        } else {
        const auto stream = locale?0:crt_stream(arg(0)), base = runtime_base_.value + 0x800;
        const bool internal=locale || symbol=="_lock" || symbol=="_unlock",unlock=symbol.starts_with("_unlock");
        if(internal && !locale && dword(0)>=1024)throw HostCallFault("CRT lock 編號超過上限");
        if (!internal && !runtime_.streams.contains(stream) && !(stream >= base && stream <= base + 0x100 && (stream - base) % 128 == 0)) throw HostCallFault("FILE 鎖定收到無效串流");
        const auto key=locale?UINT64_MAX:internal?(UINT64_C(1)<<63)|dword(0):stream;auto& lock=runtime_.file_locks[key];
        if(unlock) {
            if(lock.owner!=threads_.current || !lock.recursion)throw HostCallFault("執行緒未持有 CRT lock");
            if(!--lock.recursion)lock.owner=0;
        } else if(!lock.owner || lock.owner==threads_.current) {
            if(lock.recursion==UINT32_MAX)throw HostCallFault("CRT lock 遞迴過深");lock.owner=threads_.current;++lock.recursion;
        } else {
            auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::CrtLock;thread.wait.handles={key};
            schedule(state,memory);return std::nullopt;
        }
        }
    } else if (symbol == "fputc" || symbol == "putc" || symbol == "_write") {
        const bool write = symbol == "_write";
        const auto fd = write ? dword(0) : crt_stream(arg(1)) == runtime_base_.value + 0x880 ? 1U : crt_stream(arg(1)) == runtime_base_.value + 0x900 ? 2U : UINT32_MAX;
        if (fd < 1 || fd > 2 || !standard_open_[fd]) crt_fail(9);
        else {
            const auto count = write ? dword(2) : 1U;
            if (count > output_limit) throw HostCallFault("CRT 串流單次輸出超過上限");
            std::vector<std::uint8_t> bytes(count);
            if (write) memory.read(GuestAddress{arg(1)}, bytes); else bytes[0] = static_cast<std::uint8_t>(arg(0));
            const auto written=write_standard_output(fd,bytes);if(written.error)crt_fail(written.error==109?32:9);else result=write?written.bytes:arg(0)&255;
        }
    } else if (symbol.starts_with("CreateMutex") || symbol.starts_with("OpenMutex")) {
        const bool create=symbol.starts_with("Create"),extended=symbol.starts_with("CreateMutexEx");
        bool valid=true,inherit=!create && arg(1);const auto named=arg(create && extended?1:2);
        auto name=named?(symbol.ends_with('W')?read_utf16(memory,GuestAddress{named}):ansi_to_utf16(read_ansi(memory,named))):std::u16string{};
        if(name.size()>=260){fail(206);valid=false;}
        // 私有命名空間別名與 BaseNamedObjects 下的子目錄（物件命名空間）轉成既有具名物件名稱。
        if(valid && !name.empty())if(const auto code=win32_namespace_object_name(name,create)){fail(code);valid=false;}
        if(name.starts_with(u"Local\\"))name.erase(0,6);
        const auto suffix=name.starts_with(u"Global\\")?std::u16string_view(name).substr(7):std::u16string_view(name);
        if(valid && suffix.find(u'\\')!=suffix.npos){fail(123);valid=false;}
        if(!name.empty() && (std::any_of(runtime_.wait_states.begin(),runtime_.wait_states.end(),[&](const auto& item){return item.second.name==name;}) || std::any_of(runtime_.wait_objects.begin(),runtime_.wait_objects.end(),[&](const auto& item){return item.second.kind==WaitObject::Kind::Event && item.second.name==name;}))){fail(6);valid=false;}
        if(valid && runtime_.wait_objects.size()>=process_handle_limit){fail(8);valid=false;}
        if(extended && (dword(2)&~1U)){fail(87);valid=false;}
        if(!create && name.empty()){fail(87);valid=false;}
        if(valid) try {
            const auto existing=name.empty()?runtime_.mutex_objects.end():std::find_if(runtime_.mutex_objects.begin(),runtime_.mutex_objects.end(),[&](const auto& item){return item.second.name==name;});
            const auto requested=create?(extended?dword(3):0x1f0001U):dword(0);
            auto access=security::creation_access(requested,{0x20001U,0x20001U,0x120000U,0x1f0001U});
            const bool initial=create && (extended?(dword(2)&1U)!=0:dword(1)!=0);
            const auto handle=runtime_.allocate_wait_handle();bool local_new=existing==runtime_.mutex_objects.end();auto identity=local_new?handle:existing->first;
            bool created=local_new;MutexObject mutex;
            const auto factory=[&]{return synchronization_descriptor(memory,arg(0)).bytes;};
            if(create && arg(0)){const unsigned size=x86_?12:24;memory.check(GuestAddress{arg(0)},size,Access::Read);if(memory.load(GuestAddress{arg(0)},32)!=size)throw SecurityDescriptorError{87};inherit=memory.load(GuestAddress{arg(0)+(x86_?8:16)},32)!=0;}
            // 具名 mutex 的私有模式（預設開啟；X64ARM_RESIDENT_NAMED_MUTEX_PRIVATE=0 關閉供對照）：本程序新建的具名 mutex 仍建立共用物件
            // （其他程序可依名稱開啟、CreateMutex 得到 ERROR_ALREADY_EXISTS），但只有本程序使用期間擁有權留在本地欄位，取得／釋放走
            // 無名 mutex 的本地與 worker 路徑；其他程序開啟同名物件或 handle 要傳給其他程序時才發布到共用頁（promote_named_mutex）。
            // 很多程式以具名 mutex 當程序內的鎖（FINAL FANTASY XIII 每幀約 850 組，名稱是物件位址），原本每次都經命名空間 flock、
            // ownership lease 與跨程序喚醒。2026-11-26 FINAL FANTASY XIII 4 vCPU 讀檔後場景走動 10.9 → 14.7 FPS。
            static const bool private_named_mutex=[] {const auto* value=std::getenv("X64ARM_RESIDENT_NAMED_MUTEX_PRIVATE");return !value || std::string_view(value)!="0";}();
            if(local_new){
                mutex.name=name;
                // 診斷對照（X64ARM_TRACE_NAMED_MUTEX_ISOLATE=1）：完全不建立共用物件，連其他程序已建立的同名物件也不開啟；會破壞跨程序互斥，只供歸因。
                static const std::string isolate_filter=[] {const auto* value=std::getenv("X64ARM_TRACE_NAMED_MUTEX_ISOLATE");return std::string(value?value:"");}();
                // 值為 1 時全部隔離；否則為以逗號分隔的名稱片段，只隔離名稱含任一片段者（逐一歸因用）。
                const bool isolate_named_mutex=!isolate_filter.empty() && !name.empty() && [&]{
                    if(isolate_filter=="1")return true;
                    const auto narrow=utf16_to_utf8(name);std::size_t at=0;
                    while(at<=isolate_filter.size()){auto end=isolate_filter.find(',',at);if(end==std::string::npos)end=isolate_filter.size();
                        if(end>at && narrow.find(isolate_filter.substr(at,end-at))!=std::string::npos)return true;at=end+1;}
                    return false;}();
                if(!name.empty() && isolate_named_mutex){
                    if(!create)throw SecurityDescriptorError{2};
                    mutex.owner=initial?threads_.current:0;mutex.recursion=initial?1U:0U;mutex.security_descriptor=factory();
                }else if(!name.empty()){
                    const bool lazy=private_named_mutex && create;
                    const auto opened=open_shared_mutex(mapping_session(),name,create,initial && !lazy?threads_.current:0,1,create?ObjectSecurityFactory{factory}:ObjectSecurityFactory{},
                        [&]{poll_handle_transfers(memory,true);});
                    if(opened.error)throw SecurityDescriptorError{opened.error};created=!opened.existed;
                    // 診斷：X64ARM_TRACE_NAMED_MUTEX=1 列出每個具名 mutex 建立時是否進入私有模式（未進入時列出是否新建）。
                    static const bool trace_named=std::getenv("X64ARM_TRACE_NAMED_MUTEX")!=nullptr;
                    const bool went_private=lazy && created && opened.mutex->begin_private();
                    if(trace_named)std::fprintf(stderr,"[named_mutex] create name=%s lazy=%d created=%d private=%d thread=%llu\n",utf16_to_utf8(name).c_str(),lazy?1:0,created?1:0,went_private?1:0,static_cast<unsigned long long>(threads_.current));
                    if(went_private){
                        mutex.dormant=opened.mutex;mutex.owner=initial?threads_.current:0;mutex.recursion=initial?1U:0U;mutex.security_descriptor=factory();
                    }else{
                        mutex.shared=opened.mutex;
                        if(lazy && created && initial){SharedEventLock lock(mutex.shared->lock_descriptor());(void)mutex.shared->acquire_locked(threads_.current);}
                        if(!created)access=synchronization_access(shared_object_security(mutex.shared->descriptor()),requested,0x1f0001U);
                        for(auto& [other,saved]:runtime_.mutex_objects){
                            const auto& object_storage=saved.shared?saved.shared:saved.dormant;
                            if(object_storage && object_storage->descriptor()==mutex.shared->descriptor()){local_new=false;identity=other;saved.name=name;break;}
                        }
                    }
                }else {mutex.owner=initial?threads_.current:0;mutex.recursion=initial?1U:0U;mutex.security_descriptor=factory();}
            }else{
                const auto& saved=existing->second;const auto& object_storage=saved.shared?saved.shared:saved.dormant;
                access=synchronization_access(object_storage?shared_object_security(object_storage->descriptor()):saved.security_descriptor,requested,0x1f0001U);
            }
            WaitObject object;object.kind=WaitObject::Kind::Mutex;object.mutex=identity;object.access=access;
            if(local_new)runtime_.mutex_objects.emplace(identity,std::move(mutex));
            try {runtime_.wait_objects.emplace(handle,object);if(inherit)runtime_.handle_flags.emplace(handle,1);}
            catch(...) {runtime_.wait_objects.erase(handle);if(local_new)runtime_.mutex_objects.erase(identity);throw;}
            result=handle;if(create)last_error_=created?0:183;
        }catch(const SecurityDescriptorError& error){fail(error.code);}
    } else if (symbol == "ReleaseMutex") {
        const auto handle=runtime_.wait_objects.find(arg(0));
        // NtReleaseMutant 取用 handle 時不要求特定存取權（MUTEX_MODIFY_STATE 為保留位元）：只有 SYNCHRONIZE 的 handle 也能釋放，擁有權才是判準。
        if(handle==runtime_.wait_objects.end() || handle->second.kind!=WaitObject::Kind::Mutex)fail(6);
        else {
            auto& mutex=runtime_.mutex_objects.at(handle->second.mutex);
            if(mutex.shared){SharedEventLock lock(mutex.shared->lock_descriptor());const auto error=mutex.shared->release_locked(threads_.current);if(error)fail(error);else result=1;}
            else if(mutex.owner!=threads_.current || !mutex.recursion)fail(288);
            else {
                trace_event_operation('M',arg(0),threads_.current,memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64));
                if(!--mutex.recursion){mutex.owner=0;hand_off_released_mutex(memory,handle->second.mutex);}
                result=1;
            }
        }
    } else if(symbol.starts_with("CreateEvent") || symbol.starts_with("OpenEvent")) {
        const bool create=symbol.starts_with("Create"),extended=symbol.starts_with("CreateEventEx");bool valid=true,inherit=!create && arg(1);
        const bool exclusive=service.family=="internal-nt-event" && (dword(create?4:3)&0x20U);
        const auto name_at=arg(create?(extended?1:3):2);auto name=name_at?(symbol.ends_with('W')?read_utf16(memory,GuestAddress{name_at}):ansi_to_utf16(read_ansi(memory,name_at))):std::u16string{};
        // 私有命名空間別名與 BaseNamedObjects 下的子目錄（物件命名空間）轉成既有具名物件名稱。
        if(!name.empty())if(const auto code=win32_namespace_object_name(name,create)){fail(code);valid=false;}
        if(name.starts_with(u"Local\\"))name.erase(0,6);
        if(!name.empty() && (std::any_of(runtime_.wait_states.begin(),runtime_.wait_states.end(),[&](const auto& item){return item.second.name==name;}) || std::any_of(runtime_.mutex_objects.begin(),runtime_.mutex_objects.end(),[&](const auto& item){return item.second.name==name;}))){fail(6);valid=false;}
        if(extended && (dword(2)&~3U)){fail(87);valid=false;}
        if(!create && name.empty()){fail(87);valid=false;}
        if(runtime_.wait_objects.size()>=process_handle_limit){fail(8);valid=false;}
        if(valid) try {
            const auto requested=create?(extended?dword(3):0x1f0003U):dword(0);
            auto access=security::creation_access(requested,{0x20001U,0x20002U,0x120000U,0x1f0003U});
            if(create && arg(0)){const unsigned size=x86_?12:24;memory.check(GuestAddress{arg(0)},size,Access::Read);if(memory.load(GuestAddress{arg(0)},32)!=size)throw SecurityDescriptorError{87};inherit=memory.load(GuestAddress{arg(0)+(x86_?8:16)},32)!=0;}
            if(exclusive && inherit)throw SecurityDescriptorError{87};
            WaitObject object;object.kind=WaitObject::Kind::Event;object.name=name;object.maximum=1;object.manual_reset=create && (extended?(dword(2)&1)!=0:arg(1)!=0);object.count=create && (extended?(dword(2)&2)!=0:arg(2)!=0)?1U:0U;object.access=access;
            if(!name.empty() || exclusive) {
                if(name.empty()){const auto internal_name="exclusive-event-"+std::to_string(host_process_id())+"-"+std::to_string(runtime_.allocate_wait_handle());name.assign(internal_name.begin(),internal_name.end());}
                const auto factory=[&]{return synchronization_descriptor(memory,arg(0)).bytes;};
                auto opened=open_shared_event(mapping_session(),std::move(name),create,object.manual_reset,object.count!=0,create?ObjectSecurityFactory{factory}:ObjectSecurityFactory{},exclusive);
                if(opened.error){fail(opened.error);valid=false;}
                else {object.shared_event=std::move(opened.event);object.manual_reset=object.shared_event->manual_reset();if(opened.existed)object.access=synchronization_access(shared_object_security(object.shared_event->descriptor()),requested,0x1f0003U);if(create)last_error_=opened.existed?183:0;}
            }else object.security_descriptor=synchronization_descriptor(memory,arg(0)).bytes;
            if(valid){result=runtime_.allocate_wait_handle();runtime_.wait_objects.emplace(result,std::move(object));if(inherit)runtime_.handle_flags[result]=1;}
        }catch(const SecurityDescriptorError& error){fail(error.code);}
    } else if (symbol == "PulseEvent") {
        // 設訊號後立即喚醒此刻已在等待、條件成立的執行緒（自動重設事件只放行一個），再回到未訊號狀態；
        // 之後才開始等待的執行緒不受影響。
        const auto found=runtime_.wait_objects.find(arg(0));
        if(found==runtime_.wait_objects.end() || found->second.kind!=WaitObject::Kind::Event)fail(6);
        else if(!(found->second.access&2U))fail(5);
        else {
            found->second.set_signal(true);(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
            const auto again=runtime_.wait_objects.find(arg(0));if(again!=runtime_.wait_objects.end())again->second.set_signal(false);
            trace_event_operation('P',arg(0),threads_.current,memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64));result=1;
        }
    } else if (symbol == "SetEvent" || symbol == "ResetEvent") {
        const auto found=runtime_.wait_objects.find(arg(0));
        if(found==runtime_.wait_objects.end() || (found->second.kind!=WaitObject::Kind::Event && found->second.kind!=WaitObject::Kind::MemoryResource))fail(6);
        else if(!(found->second.access&2U))fail(5);
        else {
            // 自動重設事件還有訊號、而且有人在等：Windows 前一次 SetEvent 已放行等待者並重設事件，這次是新的一次。先解析等待再設定，
            // 兩次才不會併成一次；沒有等待者時解析不改變任何狀態，照舊合併。
            if(symbol=="SetEvent" && found->second.kind==WaitObject::Kind::Event && !found->second.manual_reset && !found->second.shared_event &&
               found->second.signaled())(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
            found->second.set_signal(symbol=="SetEvent");result=1;
            trace_event_operation(symbol=="SetEvent"?'S':'R',arg(0),threads_.current,memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64));
            // 發出訊號的呼叫者短暫保住 vCPU（與本地路徑相同，見 resident_preempt_plan）。
            if(symbol=="SetEvent")if(const auto caller=threads_.items.find(threads_.current);caller!=threads_.items.end())caller->second.wake_grant_ticks=detail::monotonic_ticks();
            // 持互斥鎖時喚醒等待者：與本地路徑相同地讓被喚醒者先跑（單核與全停路徑；排程的 awakened 會選到加權的被喚醒者）。
            static const bool wake_handoff=[] {const auto* value=std::getenv("X64ARM_MUTEX_WAKE_HANDOFF");return !value || std::string_view(value)!="0";}();
            if(symbol=="SetEvent" && wake_handoff && !found->second.shared_event && owns_local_mutex(threads_.current) &&
               resolve_thread_waits(memory,ThreadWakeScope::Objects)){
                const auto self=threads_.items.at(threads_.current).effective_priority(runtime_.process_priority_class,runtime_.process_background);
                const bool eligible=std::any_of(threads_.items.begin(),threads_.items.end(),[&](const auto& item){
                    return item.second.wake_pending && item.second.status==ThreadStatus::Runnable && !item.second.suspended &&
                        item.second.effective_priority(runtime_.process_priority_class,runtime_.process_background)>=self;});
                if(eligible)threads_.yield=threads_.prefer_awakened=true;
            }
        }
    } else if(symbol=="___lc_locale_name_func" || symbol=="__pctype_func" || symbol=="___lc_handle_func" || symbol=="___setlc_active_func" || symbol=="___unguarded_readlc_active_add_func") {
        return invoke_locale(state,memory,service);
    } else if(symbol=="iswctype" || symbol=="_isctype" || symbol=="wctype") {
        return invoke_crt_character(state,memory,service);
    } else if(symbol=="btowc" || symbol=="wctob" || symbol=="wcrtomb" || symbol=="wctomb" ||
              symbol=="mbrtowc" || symbol=="mbrlen" || symbol=="mbtowc" || symbol=="mblen" || symbol=="mbsinit") {
        return invoke_locale(state,memory,service);
    }
    else if(symbol=="___mb_cur_max_func" || symbol=="__mb_cur_max_func" || symbol=="setlocale" || symbol=="_wsetlocale" || symbol=="localeconv" || symbol=="___lc_codepage_func" || symbol=="___lc_collate_cp_func" || symbol=="__lconv_init") {
        return invoke_locale(state,memory,service);
    } else if (symbol == "rand_s") {
        if (!arg(0)) {
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,22);
                return std::nullopt;
            }
            report_crt_fast_fail(state,memory,symbol);
            return 0xc0000409U;
        } else {
            memory.check(GuestAddress{arg(0)}, 4, Access::Write);
            if (!fill_random(memory,arg(0),4)) {memory.store(GuestAddress{arg(0)},32,0);memory.store(GuestAddress{runtime_.errno_cell},32,12);result=12;}
        }
    } else if (symbol == "srand" || symbol == "rand") {
        static const bool diagnose = std::getenv("X64ARM_CRT_RANDOM_DIAGNOSTIC") != nullptr;
        const bool reseed=symbol=="srand";
        const auto teb=threads_.items.at(threads_.current).teb;
        const GuestAddress cell{teb+crt_random_offset(x86_?4:8,crt_random::slot(service.family))};
        const auto seed=crt_random::update(memory,cell,reseed,reseed?dword(0):0);
        if(!reseed)result=crt_random_value(seed);
        if (diagnose) std::fprintf(stderr, "[crt-random] function=%.*s caller=%llx state=%u value=%llu\n",
            static_cast<int>(symbol.size()), symbol.data(),
            static_cast<unsigned long long>(memory.load(GuestAddress{state.reg(Gpr::Rsp)}, x86_ ? 32 : 64)),
            seed, static_cast<unsigned long long>(result));
    }
    else if(symbol=="ScGenerateMuid"){
        result=arg(0)?nested_service(state,memory,"ole32.dll","CoCreateGuid",{arg(0)}):0x80070057U;
    }
    else if(symbol=="ScCreateConversationIndex"){
        constexpr unsigned header=22,level=5;
        const auto length=dword(0);
        const auto parent=arg(1),size_out=arg(2),output=arg(3);
        const std::uint8_t bits=x86_?32:64;
        if(!size_out || !output || (length && (!parent || length<header || (length-header)%level || length>UINT32_MAX-level)))result=0x80070057U;
        else{
            memory.check(GuestAddress{size_out},4,Access::Write);
            memory.check(GuestAddress{output},bits/8,Access::Write);
            if(length)memory.check(GuestAddress{parent},length,Access::Read);
            if(length && memory.load(GuestAddress{parent},8)!=1)result=0x80070057U;
            else{
                const auto size=length?length+level:header;
                std::array<std::uint8_t,header> suffix{};
                const auto now=runtime_.system_filetime();
                if(length){
                    // Outlook 的五個時間位元組為 FILETIME 的第 16～55 位。
                    auto root=now&UINT64_C(0xff00000000000000);
                    for(unsigned i=0;i<5;++i)root|=memory.load(GuestAddress{parent+1+i},8)<<(48-8*i);
                    const auto delta=now>=root?now-root:0;
                    const bool coarse=delta>=(UINT64_C(1)<<49);
                    const auto code=static_cast<std::uint32_t>((delta>>(coarse?23:18))&0x7fffffffU)|(coarse?0x80000000U:0U);
                    for(unsigned i=0;i<4;++i)suffix[i]=static_cast<std::uint8_t>(code>>(24-8*i));
                    if(!random_bytes(std::span(suffix).subspan(4,1)))result=0x8007000eU;
                }else{
                    suffix[0]=1;
                    for(unsigned i=0;i<5;++i)suffix[i+1]=static_cast<std::uint8_t>(now>>(48-8*i));
                    if(!random_bytes(std::span(suffix).subspan(6)))result=0x8007000eU;
                    suffix[12]=(suffix[12]&15U)|64U;
                    suffix[14]=(suffix[14]&63U)|128U;
                }
                if(!result){
                    result=nested_service(state,memory,"internal-mapi-buffer","MAPIAllocateBuffer",{size,output});
                    if(!result){
                        const auto data=memory.load(GuestAddress{output},bits);
                        if(length)memory.move(GuestAddress{data},GuestAddress{parent},length);
                        memory.write(GuestAddress{data+length},std::span(suffix).first(length?level:header));
                        memory.store(GuestAddress{size_out},32,size);
                    }
                }
            }
        }
    }
    else if(service.family=="internal-mapi-buffer"){
        const unsigned unit=x86_?4U:8U;
        const std::uint8_t bits=x86_?32:64;
        // 兩個鏈結槽放在對齊的客體標頭內，可從任一配置繼續掛接或釋放其後綴。
        constexpr unsigned header=16;
        const auto next=[&](std::uint64_t base){return memory.load(GuestAddress{base},bits);};
        const auto free_chain=[&](std::uint64_t data){
            if(!data)return;
            auto base=data-header;
            if(!allocations_.contains(base))return;
            const auto prev=memory.load(GuestAddress{base+unit},bits);
            if(prev)memory.store(GuestAddress{prev},bits,0);
            while(base && allocations_.contains(base)){
                const auto following=next(base);
                (void)free_heap(memory,base,state);
                base=following;
            }
        };
        if(symbol=="MAPIAllocateBuffer" || symbol=="MAPIAllocateMore"){
            const bool more=symbol=="MAPIAllocateMore";
            const auto output=arg(more?2:1);
            if(!output || (more && !allocations_.contains(arg(1)-header)))result=0x80070057U;
            else{
                memory.check(GuestAddress{output},unit,Access::Write);
                auto tail=more?arg(1)-header:0;
                while(tail){const auto child=next(tail);if(!child)break;tail=child;}
                if(tail)memory.check(GuestAddress{tail},unit,Access::Write);
                const auto base=allocate_heap(memory,std::uint64_t(dword(0))+header);
                if(!base)result=0x8007000eU;
                else{
                    memory.store(GuestAddress{base},bits,0);
                    memory.store(GuestAddress{base+unit},bits,tail);
                    if(tail)memory.store(GuestAddress{tail},bits,base);
                    memory.store(GuestAddress{output},bits,base+header);
                }
            }
        }else{
            const auto rows=arg(0);
            if(rows && symbol!="MAPIFreeBuffer"){
                const auto count=memory.load(GuestAddress{rows},32);
                const auto stride=8+unit;
                for(std::uint64_t i=0;i<count;++i)
                    free_chain(memory.load(GuestAddress{rows+unit+i*stride+8},bits));
            }
            free_chain(rows);
        }
    }
    else if(service.family=="internal-mapi-path"){
        const auto convert=[&]() -> std::uint32_t {
            constexpr std::uint32_t invalid=0x80070057U,missing=0x8004010fU,too_big=0x80040305U;
            if(!arg(0) || !arg(1))return invalid;
            const auto original=read_ansi(memory,arg(0),4*32767);
            auto path=utf8_to_utf16_lossy(original);
            std::replace(path.begin(),path.end(),u'/',u'\\');
            const bool unc=path.starts_with(u"\\\\");
            const bool to_unc=symbol=="ScUNCFromLocalPath";
            const auto share=network_resources::parse_path(path);
            if(unc){
                if(!share || share->share.empty())return invalid;
            }else{
                const bool drive=path.size()>=2 && path[1]==u':' &&
                    ((path[0]>=u'A' && path[0]<=u'Z') || (path[0]>=u'a' && path[0]<=u'z'));
                if(!drive || (path.size()>2 && path[2]!=u'\\'))return invalid;
            }
            auto output=original;
            if(unc!=to_unc){
                refresh_file_security_context();
                const auto& files=*filesystem_.network_files();
                const auto& scope=filesystem_.network_scope();
                if(to_unc){
                    const auto location=files.locate(scope,path);
                    if(!location.binding)return missing;
                    output=utf16_to_utf8(location.binding->remote+path.substr(2));
                }else{
                    const auto key=network_resources::canonical(share->remote());
                    const auto rows=files.connections(scope);
                    const auto binding=std::find_if(rows.begin(),rows.end(),[&](const auto& row){
                        return row->drive && network_resources::canonical(row->remote)==key;
                    });
                    if(binding==rows.end())return missing;
                    std::u16string local(1,static_cast<char16_t>((*binding)->drive));
                    local+=u':';
                    local+=share->system.empty()?u"\\":share->system;
                    output=utf16_to_utf8(local);
                }
            }
            if(output.size()>=dword(2))return too_big;
            const auto address=GuestAddress{arg(1)};
            memory.check(address,output.size()+1,Access::Write);
            memory.write(address,{reinterpret_cast<const std::uint8_t*>(output.c_str()),output.size()+1});
            return unc==to_unc?1:0;
        };
        try{result=convert();}
        catch(const MemoryFault&){result=0x80070057U;}
        catch(const HostCallFault&){result=0x80070057U;}
    }
    else if(service.family=="internal-mapi-filetime"){
        const auto left=arg(0);
        if(symbol=="FtNegFt")result=0-left;
        else if(symbol=="FtAddFt")result=left+arg(1);
        else if(symbol=="FtAdcFt"){
            const GuestAddress address{arg(2)};
            std::uint16_t carry=address.value?static_cast<std::uint16_t>(memory.load(address,16)):0;
            result=mapi_add_filetime(left,arg(1),&carry);
            if(address.value)memory.store(address,16,carry);
        }
        else if(symbol=="FtSubFt")result=left-arg(1);
        else result=left*arg(1);
        arg.return_to(state,result,true);
        return std::nullopt;
    }
    else if(service.family=="internal-mapi-hex"){
        const auto read_byte=[](void *mem,std::uint64_t at){return static_cast<std::uint8_t>(
            static_cast<GuestMemory*>(mem)->load(GuestAddress{at},8));};
        if(symbol=="UFromSz")result=mapi_unsigned_decimal(arg(0),&memory,read_byte);
        else{
            const auto write_byte=[](void *mem,std::uint64_t at,std::uint8_t value){
                static_cast<GuestMemory*>(mem)->store(GuestAddress{at},8,value);};
            const auto op=symbol=="HexFromBin"?MapiHexEncode:symbol=="FBinFromHex"?MapiHexDecode:
                          symbol=="ScBinFromHexBounded"?MapiHexBounded:MapiHexNumber;
            const auto dst=op==MapiHexNumber?0:arg(op==MapiHexEncode?2:1);
            const auto count=op==MapiHexEncode?dword(1):op==MapiHexBounded?dword(2):0;
            result=mapi_hex_convert(op,arg(0),dst,count,&memory,read_byte,write_byte);
        }
    }
    else if(service.family=="internal-mapi-property"){
        const unsigned unit=x86_?4:8;
        const auto load=[&](std::uint64_t address,std::uint8_t bits){return memory.load(GuestAddress{address},bits);};
        const auto pointer=[&](std::uint64_t address){return load(address,x86_?32:64);};
        if(symbol=="FPropCompareProp" || symbol=="LPropCompareProp" || symbol=="FPropContainsProp"){
            const bool contains=symbol=="FPropContainsProp",relation=symbol=="FPropCompareProp";
            const auto left=arg(0),right=arg(relation?2:1);
            const auto compare=[&]() -> std::uint32_t {
                if((contains || relation) && (nested_service(state,memory,"internal-mapi-property","FBadProp",{left}) ||
                    nested_service(state,memory,"internal-mapi-property","FBadProp",{right})))return 0;
                const auto type=static_cast<unsigned>(load(left,16)),other=static_cast<unsigned>(load(right,16));
                if(type!=other)return contains || relation?0:static_cast<std::uint32_t>(type-other);
                const auto a=left+8,b=right+8;
                int order=0;
                const auto flags=contains?dword(2):0;
                const auto mode=flags&0xffffU;
                if(contains && type!=30 && type!=258)return 0;
                if(relation && dword(1)==6 && type!=30 && type!=31)return 0;
                if(type==30 || type==31){
                    const auto text=[&](std::uint64_t value){
                        return type==31?read_utf16(memory,GuestAddress{pointer(value)},SIZE_MAX):
                            windows_nls_decode(read_ansi(memory,pointer(value),SIZE_MAX),process_ansi_codepage(),false).value();
                    };
                    const auto hay=text(a),needle=text(b);
                    if(relation && dword(1)==6)return windows_regex_search(hay,needle);
                    const unsigned options=flags&0x40000?7:((flags>>16)&3);
                    if(contains && (mode==1 || mode==2))
                        return windows_nls_contains(hay,needle,0x409,options,mode==2);
                    const auto compared=windows_nls_compare(hay,needle,0x409,options);
                    if(!compared)return 0;
                    order=*compared;
                }else if(type==258 || type==72){
                    const bool binary=type==258;
                    const auto size=binary?load(a,32):16,count=binary?load(b,32):16;
                    const auto x=pointer(a+(binary?unit:0)),y=pointer(b+(binary?unit:0));
                    const auto bytes=[&](std::uint64_t start,std::uint64_t length){
                        for(std::uint64_t i=0;i<length;++i){
                            const int diff=int(load(x+start+i,8))-int(load(y+i,8));
                            if(diff)return diff;
                        }
                        return 0;
                    };
                    if(contains && (mode==1 || mode==2)){
                        if(count>size)return 0;
                        const auto last=mode==2?0:size-count;
                        for(std::uint64_t offset=0;offset<=last;++offset)if(!bytes(offset,count))return 1;
                        return 0;
                    }
                    order=bytes(0,std::min(size,count));
                    if(!order)order=(size>count)-(size<count);
                }else order=mapi_scalar_order(type,load(a,64),load(b,64));
                if(contains)return order==0;
                if(!relation)return static_cast<std::uint32_t>(order);
                switch(dword(1)){
                case 0:return order<0; case 1:return order<=0; case 2:return order>0;
                case 3:return order>=0; case 4:return order==0; case 5:return order!=0;
                default:return 0;
                }
            };
            result=compare();
        }else if(symbol=="FBadRestriction" || symbol=="FBadRowSet" || symbol=="FBadRow" || symbol=="FBadProp" || symbol=="FBadEntryList"){
            const auto check=[&](std::uint64_t address,std::uint64_t size){
                if(size)memory.check(GuestAddress{address},size,Access::Read);
            };
            const auto binary=[&](std::uint64_t item){
                check(pointer(item+unit),load(item,32));
            };
            const auto entries=[&](std::uint64_t list){
                check(list,2*unit);
                const auto count=load(list,32),items=pointer(list+unit);
                check(items,count*2*unit);
                for(std::uint64_t i=0;i<count;++i)binary(items+i*2*unit);
            };
            const auto stride=mapi_property_stride(unit);
            const auto bad_property=[&](std::uint64_t prop){
                check(prop,stride);
                const auto tag=static_cast<std::uint32_t>(load(prop,32));
                if(!mapi_valid_property_tag(tag))return true;
                const auto value=prop+8;
                unsigned width;
                switch(tag&0xffffU){
                case 30: case 31:
                    return nested_service(state,memory,"kernel32.dll",(tag&1)?"IsBadStringPtrW":"IsBadStringPtrA",
                                          {pointer(value),x86_?UINT32_MAX:UINT64_MAX})!=0;
                case 258:binary(value);return false;
                case 72:check(pointer(value),16);return false;
                case 0x101e: case 0x101f:
                    return nested_service(state,memory,"internal-mapi-string-probe",(tag&1)?"FBadRglpszW":"FBadRglpszA",
                                          {pointer(value+unit),load(value,32)})!=0;
                case 0x1102:entries(value);return false;
                case 0x1002:width=2;break;
                case 0x1003: case 0x1004:width=4;break;
                case 0x1005: case 0x1006: case 0x1007: case 0x1014: case 0x1040:width=8;break;
                case 0x1048:width=16;break;
                default:return false;
                }
                check(pointer(value+unit),load(value,32)*width);
                return false;
            };
            const auto bad_row=[&](std::uint64_t row){
                check(row,8+unit);
                const auto props=pointer(row+8),count=load(row+4,32);
                if(!props)return true;
                check(props,count*stride);
                for(std::uint64_t i=0;i<count;++i)if(bad_property(props+i*stride))return true;
                return false;
            };
            const auto base=arg(0);
            try{
                if(!base)result=1;
                else if(symbol=="FBadRestriction")result=mapi_bad_restriction(memory,unit,base,bad_property);
                else if(symbol=="FBadEntryList")entries(base);
                else if(symbol=="FBadProp")result=bad_property(base);
                else if(symbol=="FBadRow")result=bad_row(base);
                else{
                    const auto count=load(base,32);
                    const auto row_size=8+unit;
                    check(base,unit+count*row_size);
                    for(std::uint64_t i=0;i<count && !result;++i)result=bad_row(base+unit+i*row_size);
                }
            }catch(const MemoryFault&){result=1;}
        }else if(symbol=="FBadColumnSet" || symbol=="FBadSortOrderSet"){
            const bool sort=symbol=="FBadSortOrderSet";
            const auto base=arg(0);
            const unsigned header=sort?12:4,stride=sort?8:4;
            try{
                const auto count=load(base,32);
                memory.check(GuestAddress{base},header+count*stride,Access::Read);
                const auto categories=sort?load(base+4,32):0;
                if(sort)result=categories>count || load(base+8,32)>categories;
                for(std::uint64_t i=0;i<count && !result;++i){
                    const auto row=base+header+i*stride;
                    auto tag=static_cast<std::uint32_t>(load(row,32));
                    // 排序鍵的 MVI_PROP 代表多值屬性中的個別值。
                    if(sort && (tag&0x3000U)==0x3000U)tag&=~0x2000U;
                    result=(tag&0xffffU)==10 || !mapi_valid_property_tag(tag);
                    if(sort && !result){
                        const auto order=load(row+4,32);
                        if(order==2)result=!i || i>=categories;
                        else if(order==4 || order==8)result=!i || i>categories;
                        else result=order>1;
                    }
                }
            }catch(const MemoryFault&){result=1;}
        }else if(symbol=="FBadRglpNameID"){
            const auto count=dword(1);
            try{
                if(count)memory.check(GuestAddress{arg(0)},std::uint64_t(count)*unit,Access::Read);
                for(std::uint32_t i=0;i<count && !result;++i){
                    const auto entry=pointer(arg(0)+std::uint64_t(i)*unit);
                    memory.check(GuestAddress{entry},3*unit,Access::Read);
                    memory.check(GuestAddress{pointer(entry)},16,Access::Read);
                    const auto kind=load(entry+unit,32);
                    if(kind==1){
                        auto name=pointer(entry+2*unit);
                        while(load(name,16))name+=2;
                    }else result=kind!=0;
                }
            }catch(const MemoryFault&){result=1;}
        }else if(symbol=="FEqualNames"){
            const auto a=arg(0),b=arg(1);
            if(a && b){
                const auto ga=pointer(a),gb=pointer(b);
                if(load(ga,64)==load(gb,64) && load(ga+8,64)==load(gb+8,64)){
                    const auto kind=load(a+unit,32);
                    if(kind==load(b+unit,32)){
                        if(kind!=1)result=load(a+2*unit,32)==load(b+2*unit,32);
                        else{
                            const auto left=pointer(a+2*unit),right=pointer(b+2*unit);
                            if(!left || !right)result=left==right;
                            else{
                                const auto t=threads_.items.find(threads_.current);
                                const auto locale=t!=threads_.items.end() && t->second.locale?t->second.locale:0x409U;
                                result=windows_nls_compare(read_utf16(memory,GuestAddress{left},SIZE_MAX),
                                    read_utf16(memory,GuestAddress{right},SIZE_MAX),locale,0)==0;
                            }
                        }
                    }
                }
            }
        }else if(symbol=="FBadPropTag")result=!mapi_valid_property_tag(dword(0));
        else{
            const bool id_only=symbol=="LpValFindProp";
            auto item=arg(id_only?2:0);
            const auto count=dword(1),tag=dword(id_only?0:2);
            const auto stride=mapi_property_stride(x86_?4:8);
            for(std::uint32_t i=0;item && i<count;++i,item+=stride){
                const auto candidate=static_cast<std::uint32_t>(memory.load(GuestAddress{item},32));
                if(mapi_property_matches(candidate,tag,id_only)){result=item;break;}
            }
        }
    }
    else if(service.family=="internal-mapi-swap"){
        const bool wide=symbol=="SwapPlong";
        const std::uint8_t bits=wide?32:16;
        const auto count=static_cast<std::uint32_t>(arg(1));
        auto address=arg(0);
        for(std::uint32_t i=0;i<count;++i,address+=bits/8){
            const auto value=memory.load(GuestAddress{address},bits);
            memory.store(GuestAddress{address},bits,wide?__builtin_bswap32(static_cast<std::uint32_t>(value)):__builtin_bswap16(static_cast<std::uint16_t>(value)));
        }
    }
    else if(symbol=="MapiCopyW"){
        const auto bytes=utf16_bytes(read_utf16(memory,GuestAddress{arg(1)},1048575));
        memory.write(GuestAddress{arg(0)},bytes);
        result=static_cast<std::uint32_t>(bytes.size());
    }
    else if (symbol.starts_with("lstrcmp") || symbol=="MapiCompareW") {
        const bool wide=symbol.ends_with('W'),ignore_case=symbol.starts_with("lstrcmpi");
        const bool mapi=symbol=="MapiCompareW";
        const auto a=arg(mapi?1:0),b=arg(mapi?2:1);
        auto left=a?(wide?read_utf16(memory,GuestAddress{a}):ansi_to_utf16_lossy(read_ansi(memory,a))):std::u16string{};
        auto right=b?(wide?read_utf16(memory,GuestAddress{b}):ansi_to_utf16_lossy(read_ansi(memory,b))):std::u16string{};
        if(ignore_case){for(auto& c:left)c=unicode_case_unit(c,true);for(auto& c:right)c=unicode_case_unit(c,true);}
        const int order=left<right?-1:left>right?1:0;
        result=static_cast<std::uint32_t>(mapi?order+2:order);
    } else if ((symbol.starts_with("GetShortPathName") || symbol.starts_with("GetLongPathName"))) {
        const bool wide=symbol.ends_with('W'),short_path=symbol.starts_with("GetShortPathName");
        auto path=!arg(0)?std::u16string{}:wide?read_utf16(memory,GuestAddress{arg(0)}):ansi_to_utf16_lossy(read_ansi(memory,arg(0)));
        if(!arg(0))fail(87);
        else if(path.empty())fail(short_path?161:3);
        else if(path.find_first_of(u"*?",path.starts_with(u"\\\\?\\")?4:0)!=path.npos)fail(123);
        else {
            // 保留相對路徑、分隔符與磁碟前綴；一般路徑逐層取回映射目錄中的實際檔名。
            const auto type=windows_dos_path_type(path);
            const bool disk_path=type==WindowsDosPathType::DriveAbsolute || type==WindowsDosPathType::DriveRelative;
            std::uint32_t error=0;
            if(!short_path && (disk_path || type==WindowsDosPathType::Relative || type==WindowsDosPathType::Rooted)){
                for(std::size_t at=disk_path?2:0;at<path.size();){
                    if(windows_path_separator(path[at])){++at;continue;}
                    const auto end=path.find_first_of(u"\\/",at);
                    const auto leaf=path.substr(at,end-at);
                    if(leaf==u"." || leaf==u".." || leaf.find(u':')!=leaf.npos){at+=leaf.size();continue;}
                    const auto parent=at?utf16_to_utf8(path.substr(0,at)):".";
                    const auto matches=filesystem_.list(parent,[&](std::string_view name){
                        const auto text=utf8_to_utf16_lossy(name);
                        return text.size()==leaf.size() && std::equal(text.begin(),text.end(),leaf.begin(),
                            [](char16_t a,char16_t b){return unicode_case_unit(a,true)==unicode_case_unit(b,true);});
                    });
                    if(matches.error || matches.entries.empty()){error=matches.error?matches.error:2;break;}
                    const auto exact=std::find_if(matches.entries.begin(),matches.entries.end(),[&](const auto& entry){
                        return utf8_to_utf16_lossy(entry.name)==leaf;
                    });
                    const auto& entry=exact==matches.entries.end()?matches.entries.front():*exact;
                    const auto spelling=utf8_to_utf16_lossy(entry.name);
                    path.replace(at,leaf.size(),spelling);
                    at+=spelling.size();
                }
            }
            const auto ansi=utf16_to_ansi(path);
            if(!error)error=filesystem_.information(ansi).error;
            if(error)fail(error);
            else {
                // 映射磁碟未配置 DOS 別名，使用客體可重新開啟的原名。
                const auto length=wide?path.size():ansi.size();
                result=length+1;
                if(arg(1) && dword(2)>length){
                    if(wide)memory.write(GuestAddress{arg(1)},utf16_bytes(path));
                    else {
                        std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());
                        bytes.push_back(0);
                        memory.write(GuestAddress{arg(1)},bytes);
                    }
                    result=length;
                }
            }
        }
    }
    else if (symbol.starts_with("lstrcpyn")) {
        const auto count=std::bit_cast<std::int32_t>(dword(2));
        result=arg(0);
        if(count>0){
            if(count>1048576)throw HostCallFault("Win32 字串長度超過上限");
            const auto unit=symbol.ends_with('W')?2U:1U;
            std::vector<std::uint8_t> bytes;
            for(std::int32_t i=0;i<count-1;++i){
                const auto value=memory.load(GuestAddress{arg(1)+static_cast<std::uint64_t>(i)*unit},static_cast<std::uint8_t>(unit*8));
                if(!value)break;
                for(unsigned n=0;n<unit;++n)bytes.push_back(static_cast<std::uint8_t>(value>>(n*8)));
            }
            bytes.resize(bytes.size()+unit);memory.write(GuestAddress{arg(0)},bytes);
        }
    }
    else if (symbol.starts_with("lstrlen") || symbol.starts_with("lstrcpy") || symbol.starts_with("lstrcat")) {
        const bool wide=symbol.ends_with('W');
        if(symbol.starts_with("lstrlen"))result=!arg(0)?0:wide?read_utf16(memory,GuestAddress{arg(0)},1048575).size():read_ansi(memory,arg(0),1048575).size();
        else if(arg(0) && arg(1)) {
            if(wide) {
                auto text=read_utf16(memory,GuestAddress{arg(1)},1048575);
                if(symbol.starts_with("lstrcat"))text=read_utf16(memory,GuestAddress{arg(0)},1048575)+text;
                if(text.size()>1048575)throw HostCallFault("Win32 字串超過上限");
                memory.write(GuestAddress{arg(0)},utf16_bytes(text));
            }else {
                auto text=read_ansi(memory,arg(1),1048575);
                if(symbol.starts_with("lstrcat"))text=read_ansi(memory,arg(0),1048575)+text;
                if(text.size()>1048575)throw HostCallFault("Win32 字串超過上限");
                std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);memory.write(GuestAddress{arg(0)},bytes);
            }
            result=arg(0);
        }
    } else if (symbol == "wcslen" || symbol == "wcsnlen" || symbol == "strnlen") {
        result=crt_bounded_length(memory,arg(0),symbol=="wcslen"?UINT64_MAX:arg(1),symbol=="strnlen"?1U:2U);
    } else if (symbol == "memchr") {
        if (arg(2) > memory.limit() || arg(2) > UINT64_MAX - arg(0)) throw HostCallFault("memchr 範圍超過上限");
        for (std::uint64_t i = 0; i < arg(2); ++i) if (memory.load(GuestAddress{arg(0) + i}, 8) == (arg(1) & 255)) { result = arg(0) + i; break; }
    } else if (symbol == "_strdup" || symbol == "__std_exception_copy" || symbol == "__std_exception_destroy") {
        if(symbol=="_strdup")result=crt_duplicate_string(memory,arg(0));
        else {crt_exception_data(state,memory,arg(0),symbol=="__std_exception_copy"?arg(1):arg(0),symbol=="__std_exception_destroy");result=0;}
    } else if (symbol == "strspn" || symbol == "strcspn") {
        const auto text = read_ansi(memory, arg(0)), accept = read_ansi(memory, arg(1));
        result = symbol=="strspn"?text.find_first_not_of(accept):text.find_first_of(accept); if (result == std::string::npos) result = text.size();
    } else if(crt_character_operation(service)) {
        return invoke_crt_character(state,memory,service);
    } else if (symbol == "_fileno") {
        const auto p = crt_stream(arg(0)), begin = runtime_base_.value + 0x800;
        if (p >= begin && p <= begin + 0x100 && (p - begin) % 0x80 == 0 && standard_open_[(p - begin) / 0x80]) result = (p - begin) / 0x80;
        else if (runtime_.streams.contains(p)) result=runtime_.streams.at(p).descriptor;
        else crt_fail(9);
    } else if (symbol == "_isatty" || symbol == "_get_osfhandle" || symbol == "_setmode") {
        const auto fd = dword(0);
        if (fd >= 3 || !standard_open_[fd]) { crt_fail(9); if (symbol == "_isatty") result = 0; else if (symbol == "_get_osfhandle") result = UINT64_MAX; }
        else if (symbol == "_get_osfhandle") result = 0x100 + fd;
        else if (symbol == "_isatty") result = 0; // 標準串流為收集管線，沒有終端。
        else if (dword(1) != 0x4000 && dword(1) != 0x8000 && dword(1) != 0x10000 && dword(1) != 0x20000 && dword(1) != 0x40000) crt_fail(22);
        else { result = runtime_.descriptor_modes[fd]; runtime_.descriptor_modes[fd] = dword(1); }
    } else if (symbol.starts_with("CharToOem") || symbol.starts_with("OemToChar")) {
        const bool wide=symbol.ends_with('W'),to_oem=symbol.starts_with("CharToOem");
        const bool counted=symbol.find("Buff")!=std::string_view::npos;
        if(wide && arg(0)==arg(1)){fail(487);}
        else if(!arg(0) || !arg(1)){fail(87);}
        else {
            // 與 GetACP/GetOEMCP 及 CP_ACP/CP_OEMCP 相同的程序碼頁。
            // 先完成輸入快照，ANSI 同址或部分重疊時也不會破壞未讀資料。
            const auto count=counted?dword(2):0U;
            if(count>1048576)throw HostCallFault("OEM 轉換超過上限");
            std::vector<std::uint8_t> output;
            std::size_t capacity=count;
            if(wide && to_oem){
                auto text=counted?read_utf16_counted(memory,GuestAddress{arg(0)},count):read_utf16(memory,GuestAddress{arg(0)});
                if(!counted)text.push_back(0);
                capacity=text.size()*sizeof(char16_t);
                const auto bytes=process_ansi_is_utf8()?utf16_to_utf8_lossy(text):utf16_to_ansi(text);
                output.assign(bytes.begin(),bytes.end());
            }else{
                std::string bytes;
                if(counted){bytes.resize(count);memory.read(GuestAddress{arg(0)},{reinterpret_cast<std::uint8_t*>(bytes.data()),bytes.size()});}
                else {bytes=read_ansi(memory,arg(0));bytes.push_back(0);}
                if(wide){const auto text=process_ansi_is_utf8()?utf8_to_utf16_lossy(bytes):ansi_to_utf16(bytes);output=utf16_bytes(text);output.resize(text.size()*2);}
                else {
                    capacity=bytes.size();
                    // OEM 與 ANSI 同一碼頁：UTF-8 時清理無效序列，DBCS 碼頁原樣複製。
                    const auto converted=process_ansi_is_utf8()?utf16_to_utf8(utf8_to_utf16_lossy(bytes)):bytes;
                    output.assign(converted.begin(),converted.end());
                }
            }
            // W 轉 OEM 的目的容量以 UTF-16 輸入所佔位元組數計算；UTF-8 展開不得越界。
            // BOOL 依契約表示有效參數，底層轉碼失敗仍透過 LastError 保留。
            if((to_oem || !wide) && output.size()>capacity)last_error_=122;
            else memory.write(GuestAddress{arg(1)},output);
            result=1;
        }
    } else if (symbol == "WideCharToMultiByte" || symbol == "MultiByteToWideChar") {
        const bool wide = symbol == "WideCharToMultiByte";
        const auto count = sint(3), capacity = sint(5); const auto codepage = dword(0),flags=dword(1);
        const auto page=resolve_ansi_alias(codepage);
        // 診斷（X64ARM_TRACE_MBTOWC=1）：前 80 次 MultiByteToWideChar 的碼頁、解析後碼頁、長度與輸入前 24 位元組。
        if(static const bool trace_mb=std::getenv("X64ARM_TRACE_MBTOWC")!=nullptr;trace_mb && !wide && arg(2)){
            static std::mutex seen_lock;static std::set<std::string> seen;
            {
                std::string hex;try{const auto n=count<0?24U:static_cast<unsigned>(std::min(count,24));for(unsigned i=0;i<n;++i){const auto b=static_cast<unsigned>(memory.load(GuestAddress{arg(2)+i},8));if(count<0 && !b)break;char t[4];std::snprintf(t,sizeof t,"%02x ",b);hex+=t;}}catch(...){hex+="?";}
                const std::lock_guard guard(seen_lock);
                if(seen.size()<400 && seen.insert(std::to_string(codepage)+":"+hex).second)std::fprintf(stderr,"[mbtowc] codepage=%u page=%u flags=%#x count=%d capacity=%d bytes=%s\n",codepage,page,flags,count,capacity,hex.c_str());
            }
        }
        // 檢查與換算見 convert_nls_string（nls_conversion.hpp，worker 本地路徑共用）；這裡只寫回輸出與 LastError。
        const auto converted=detail::convert_nls_string(memory,wide,codepage,flags,arg(2),count,arg(4),capacity,wide?arg(6):0,wide?arg(7):0);
        if(converted.error==1113 || converted.error==50){fail(converted.error);arg.return_to(state,0);return std::nullopt;}
        if(converted.error)fail(converted.error);
        else {
            if(wide && arg(7))memory.store(GuestAddress{arg(7)},32,converted.used_default?1:0);
            if (!capacity) result = converted.required;
            else if (static_cast<std::size_t>(capacity) < converted.required) fail(122);
            else { memory.write(GuestAddress{arg(4)}, converted.output); result = converted.required; }
        }
    } else if (symbol == "AreFileApisANSI") result = 1;
    else if(symbol=="IsDBCSLeadByteEx"){
        const auto page=resolve_ansi_alias(dword(0));const auto info=windows_nls_codepage(page);
        if(!info)fail(87);else result=info->maximum_character_bytes>1 && info->lead[static_cast<std::uint8_t>(arg(1))];
    }
    else if (symbol == "IsWow64Process" || symbol == "IsWow64Process2") {
        std::array<std::uint64_t,5> information{};
        std::uint32_t pid{},target_bits{};
        const auto error=process_basic_information(memory,arg(0),information,pid,target_bits);
        if(error)fail(error);
        else if(!arg(1))fail(87);
        else {
            // 沿程序查詢共用權限與生命週期；架構屬於目標程序，不能取呼叫者的 ABI。
            // 虛擬 Windows 系統為 AMD64，pNativeMachine 是可選輸出。
            if(symbol=="IsWow64Process")memory.store(GuestAddress{arg(1)},32,target_bits==32?1:0);
            else {
                memory.check(GuestAddress{arg(1)},2,Access::Write);
                if(arg(2))memory.check(GuestAddress{arg(2)},2,Access::Write);
                memory.store(GuestAddress{arg(1)},16,target_bits==32?0x14c:0);
                if(arg(2))memory.store(GuestAddress{arg(2)},16,0x8664);
            }
            result=1;
        }
    }
    else if (symbol == "GetCurrentProcess") result = UINT64_MAX;
    else if (symbol == "GetCurrentThread") result = UINT64_MAX - 1;
    else if(symbol=="GetConsoleMode" || symbol=="SetConsoleMode" || symbol=="SetStdHandle" || symbol.starts_with("ReadConsole") || symbol.starts_with("WriteConsole"))return invoke_console(state,memory,service);
    else if (symbol == "GetConsoleCP" || symbol == "GetConsoleOutputCP" || symbol == "SetConsoleCP" || symbol == "SetConsoleOutputCP") return invoke_console_control(state,memory,service);
    else if (symbol == "GetFileType" || symbol == "GetHandleInformation" || symbol=="SetHandleInformation") {
        const auto handle = arg(0);
        const bool standard = handle >= 0x100 && handle < 0x103 && standard_open_[handle - 0x100];
        const bool socket=runtime_.network.sockets.contains(handle);
        const bool valid=runtime_.object_directories.contains(handle) || wait_completion_handles_.contains(handle) || debug_object_handles_.contains(handle) || reserve_object_handles_.contains(handle) || bluetooth_handle(handle) || power_requests_.contains(handle) || transaction_handle(handle) || job_handle(handle) || mapping_handle(handle) || process_signaled(handle).has_value() || standard || files_.contains(handle) || socket || runtime_.wait_objects.contains(handle) || runtime_.process_thread_handles.contains(handle) || runtime_.completion_ports.contains(handle) || runtime_.process_snapshots.contains(handle) || runtime_.token_handles.contains(handle);
        if (!valid) fail(6);
        else if (symbol == "GetFileType") result = windows_file_type(handle);
        else if(symbol=="SetHandleInformation"){
            if((dword(1)|dword(2))&~3U)fail(87);
            else {auto& flags=runtime_.handle_flags[handle];flags=(flags&~dword(1))|(dword(2)&dword(1));result=1;}
        }else { memory.store(GuestAddress{arg(1)}, 32, runtime_.handle_flags[handle]); result = 1; }
    } else if (symbol == "IsDebuggerPresent") result = debugger_attached() || process_debugger::self(memory,peb_base_,runtime_.network.external_io).present;
    else if(symbol=="IsProcessorFeaturePresent")result=windows_processor_feature(static_cast<std::uint32_t>(arg(0)),x86_);
    else if(symbol=="GetEnabledXStateFeatures")result=virtual_xstate_mask;
    else if(symbol=="RtlGetEnabledExtendedFeatures")result=virtual_xstate_mask&arg(0);
    else if (symbol == "QueryPerformanceCounter" || symbol == "QueryPerformanceFrequency") {
        memory.store(GuestAddress{arg(0)}, 64, symbol == "QueryPerformanceFrequency" ? 10000000 : runtime_.clock_ticks);
        result = 1;
    } else if (symbol == "GetSystemTimeAsFileTime") {
        memory.store(GuestAddress{arg(0)}, 64, runtime_.system_filetime());
    }
    else if (symbol == "GetTickCount") result = static_cast<std::uint32_t>(runtime_.clock_ticks / 10000);
    else throw HostCallFault("尚未實作相容服務：" + std::string(symbol));
    arg.return_to(state, result,symbol=="VerSetConditionMask" || symbol=="GetEnabledXStateFeatures" || symbol=="RtlGetEnabledExtendedFeatures"); return std::nullopt;
}
#include "windows_resutils.inc"
}

namespace x64arm::detail {
NlsConversion convert_nls_string(GuestMemory& memory,bool wide,std::uint32_t codepage,std::uint32_t flags,std::uint64_t source,
                                 std::int32_t count,std::uint64_t destination,std::int32_t capacity,std::uint64_t default_char,
                                 std::uint64_t used_default_pointer){
    NlsConversion result;const auto fail=[&](std::uint32_t error){result.error=error;return result;};
    const auto page=resolve_ansi_alias(codepage);
    const auto page_info=windows_nls_codepage(page);
    const bool legacy_composition=codepage==0 || codepage==3 || page==1252;
    const bool multibyte=page!=65001 && page!=1252;
    // CP_ACP／CP_OEMCP／CP_THREAD_ACP 別名解析到 UTF-8 時，舊碼頁的組合／預設字元／最佳對應旗標（WC_COMPOSITECHECK、WC_DISCARDNS、WC_SEPCHARS、
    // WC_DEFAULTCHAR、WC_NO_BEST_FIT_CHARS）照樣接受且不影響結果（Java 啟動器以 CP_THREAD_ACP 帶 0x640）。
    // 虛擬系統的 ACP 就是 65001：程式從 GetACP()／LOCALE_IDEFAULTANSICODEPAGE／CRT 地區碼頁取得的 65001 代表「系統 ANSI 碼頁」，
    // 依舊碼頁寫法帶 lpDefaultChar／lpUsedDefaultChar 與上述旗標（舊版 MSVC STL 的 _Wcrtomb 以地區碼頁、&defused 逐字轉換，
    // std::codecvt／wstring_convert 都經過它）。文件規定明確 CP_UTF8 帶這兩個指標要回 ERROR_INVALID_PARAMETER，但在 ACP=65001 的系統上
    // 兩種用法無法區分，因此 WideCharToMultiByte 的 65001 比照別名接受；lpUsedDefaultChar 在發生替換時設為 TRUE。
    const bool ansi_alias=codepage==0 || codepage==1 || codepage==3 || (wide && codepage==65001 && process_ansi_is_utf8());
    // 明確指定的舊碼頁（932、936、949、950、單位元組碼頁等）同樣接受組合／預設字元旗標：文件只規定 UTF-8、GB18030、UTF-7、
    // ISO-2022（50220～50229）、ISCII（57002～57011）與 42 的 dwFlags 必須為 0（或只有 WC_ERR_INVALID_CHARS）。
    // Ys Origin 以 WideCharToMultiByte(932, WC_COMPOSITECHECK|WC_DISCARDNS) 轉換所有介面字串，被拒絕時文字全部變空。
    const bool flagless_page=page==42 || (page>=50220 && page<=50229) || (page>=57002 && page<=57011);
    const auto allowed_flags=wide?(codepage==1252?0x6f0U:multibyte && page!=54936?(ansi_alias || !flagless_page?0x670U:0x400U):ansi_alias?0x6f0U:0x80U):(legacy_composition?0xfU:multibyte && page!=54936?0xfU:8U); // 多位元組碼頁同樣接受 MB_USEGLYPHCHARS（4）：只影響控制字元改用字形字元，轉換結果相同。
    if (!page_info) return fail(87);
    if(page==65000 && wide && (default_char || used_default_pointer))return fail(87);
    if(page==65000 && flags)return fail(1004);
    if((flags&~allowed_flags) || (!wide && (flags&3)==3))return fail(1004);
    if (count == 0 || count < -1 || capacity < 0 || !source || (!destination && capacity) || source==destination) return fail(87);
    {
        auto& output=result.output; auto& required=result.required;
        try {
            if (wide) {
                std::u16string text;
                if (count == -1) { text = read_utf16(memory, GuestAddress{source}); text.push_back(0); }
                else {
                    if (count > 1048576) throw HostCallFault("UTF-16 轉換超過上限");
                    text=read_utf16_counted(memory,GuestAddress{source},static_cast<std::size_t>(count));
                }
                bool used_default=false;
                if(multibyte){
                    std::string replacement(1,default_char?static_cast<char>(memory.load(GuestAddress{default_char},8)):'?');
                    if(default_char && page_info->lead[static_cast<unsigned char>(replacement[0])])replacement.push_back(static_cast<char>(memory.load(GuestAddress{default_char+1},8)));
                    auto converted=windows_nls_encode(text,page,(flags&0x400U)!=0,replacement,(flags&0x80U)!=0);if(!converted)throw std::invalid_argument("無法轉換指定碼頁");
                    output=std::move(converted->bytes);used_default=converted->used_default;
                }else if(page==1252){const auto bytes=utf16_to_cp1252(text,default_char?static_cast<char>(memory.load(GuestAddress{default_char},8)):'?',used_default);output.assign(bytes.begin(),bytes.end());}
                else {
                    // UTF-8：沒有 WC_ERR_INVALID_CHARS 時，孤立的代理字元依 Windows（Vista 起）換成 U+FFFD；有此旗標才回 ERROR_NO_UNICODE_TRANSLATION。
                    std::u16string repaired;
                    if(!(flags&0x80U))for(std::size_t i=0;i<text.size();++i){
                        const auto unit=text[i];
                        const bool high=unit>=0xd800 && unit<=0xdbff,low=unit>=0xdc00 && unit<=0xdfff;
                        const bool paired=high && i+1<text.size() && text[i+1]>=0xdc00 && text[i+1]<=0xdfff;
                        if((high && !paired) || low){if(!used_default)repaired.assign(text,0,i);used_default=true;repaired.push_back(0xfffd);continue;}
                        if(used_default){repaired.push_back(unit);if(paired)repaired.push_back(text[i+1]);}
                        if(paired)++i;
                    }
                    const auto bytes=utf16_to_utf8(used_default?std::u16string_view(repaired):std::u16string_view(text));output.assign(bytes.begin(),bytes.end());
                }
                result.used_default=used_default;required=output.size();
            } else {
                std::string text;
                if (count == -1) { text = read_ansi(memory, source); text.push_back(0); }
                else {
                    if (count > 1048576) throw HostCallFault("UTF-8 轉換超過上限");
                    text.resize(static_cast<std::size_t>(count));
                    memory.read(GuestAddress{source},std::span(reinterpret_cast<std::uint8_t*>(text.data()),text.size()));
                }
                std::u16string converted;
                if(multibyte){auto value=windows_nls_decode(text,page,(flags&8)!=0);if(!value)throw std::invalid_argument("無效的多位元組字元");converted=std::move(*value);}
                else converted=page==1252?cp1252_to_utf16(text):(flags&8)?utf8_to_utf16(text):utf8_to_utf16_lossy(text);
                // 相容延伸：虛擬 UTF-8 ACP/THREAD_ACP 仍接受舊 CRT 的組合旗標。
                // 明確 CP_UTF8 保持僅 0/MB_ERR_INVALID_CHARS；不忽略 NFC/NFD 語意。
                // CP1252 的映射字元已是 NFC；ACP 的既有 flags=0/8 保留 UTF-8 碼點。
                if((page==1252 && (flags&2)) || ((multibyte || codepage==0 || codepage==3) && (flags&3))){auto normalized=normalize_utf16(converted,(flags&2)==0);if(!normalized)return fail(50);converted=std::move(*normalized);}
                required = converted.size(); output = utf16_bytes(converted); output.resize(required * 2);
            }
        } catch (const std::invalid_argument&) { output.clear(); required=0; return fail(1113); }
    }
    return result;
}
}
