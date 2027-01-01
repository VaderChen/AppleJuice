#pragma once
#include <array>
#include <span>
#include <string_view>
#include <cstdint>
namespace x64arm::mf {
using Guid=std::array<std::uint8_t,16>;
inline constexpr unsigned audio_renderer_activation=5,video_renderer_activation=8,asf_sink_activation=9,encoder_activation=10;
enum Kind:unsigned {Attributes,Buffer,Sample,MediaType,Async,Event,Queue,Stream,Presentation,TypeHandler,Manager,Surface,Activate,TwoD,TwoD2,Transform,Generator,Shutdown,Source,MediaStream,Reader,Writer,ByteStream,Resolver,Topology,TopologyNode,Session,Clock,RateControl,RateSupport,Collection,GetService,SimpleVolume,StreamVolume,ComStream,LegacyBuffer,PluginControl,TimeSource,StateSink,TrackedSample,SampleAllocator,AllocatorCallback,HostCallback,D3D12Sync,D3D12SyncObject,DesiredSample,TranscodeProfile,VideoOutputState,SystemUnderlyingClock,ClockRateMatch,AsfContentInfo,AsfProfile,AsfStreamConfig,AsfMutex,AsfSplitter,AsfSelector,AsfIndexer,AsfMultiplexer};
constexpr Kind last_kind=AsfMultiplexer;
constexpr Guid guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};}
constexpr Guid unknown=guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_Attributes=guid(0x2cd2d921,0xc447,0x44a7,{0xa1,0x3c,0x4a,0xda,0xbf,0xc2,0x47,0xe3});
constexpr Guid iid_Buffer=guid(0x045fa593,0x8799,0x42b8,{0xbc,0x8d,0x89,0x68,0xc6,0x45,0x35,0x07});
constexpr Guid iid_Sample=guid(0xc40a00f2,0xb93a,0x4d80,{0xae,0x8c,0x5a,0x1c,0x63,0x4f,0x58,0xe4});
constexpr Guid iid_MediaType=guid(0x44ae0fa8,0xea31,0x4109,{0x8d,0x2e,0x4c,0xae,0x49,0x97,0xc5,0x55});
constexpr Guid iid_Async=guid(0xac6b7889,0x0740,0x4d51,{0x86,0x19,0x90,0x59,0x94,0xa5,0x5c,0xc6});
constexpr Guid iid_Event=guid(0xdf598932,0xf10c,0x4e39,{0xbb,0xa2,0xc3,0x08,0xf1,0x01,0xda,0xa3});
constexpr Guid iid_Queue=guid(0x36f846fc,0x2256,0x48b6,{0xb5,0x8e,0xe2,0xb6,0x38,0x31,0x65,0x81});
constexpr Guid iid_Stream=guid(0x56c03d9c,0x9dbb,0x45f5,{0xab,0x4b,0xd8,0x0f,0x47,0xc0,0x59,0x38});
constexpr Guid iid_Presentation=guid(0x03cb2711,0x24d7,0x4db6,{0xa1,0x7f,0xf3,0xa7,0xa4,0x79,0xa5,0x36});
constexpr Guid iid_TypeHandler=guid(0xe93dcf6c,0x4b07,0x4e1e,{0x81,0x23,0xaa,0x16,0xed,0x6e,0xad,0xf5});
constexpr Guid iid_Manager=guid(0xeb533d5d,0x2db6,0x40f8,{0x97,0xa9,0x49,0x46,0x92,0x01,0x4f,0x07});
constexpr Guid iid_Surface=guid(0xe7174cfa,0x1c9e,0x48b1,{0x88,0x66,0x62,0x62,0x26,0xbf,0xc2,0x58});
constexpr Guid iid_Activate=guid(0x7fee9e9a,0x4a89,0x47a6,{0x89,0x9c,0xb6,0xa5,0x3a,0x70,0xfb,0x67});
constexpr Guid MF_MT_MAJOR_TYPE=guid(0x48eba18e,0xf8c9,0x4687,{0xbf,0x11,0x0a,0x74,0xc9,0xf9,0x6a,0x8f});
constexpr Guid MF_MT_SUBTYPE=guid(0xf7e34c9a,0x42e8,0x4714,{0xb7,0x4b,0xcb,0x29,0xd7,0x2c,0x35,0xe5});
constexpr Guid MF_MT_AUDIO_NUM_CHANNELS=guid(0x37e48bf5,0x645e,0x4c5b,{0x89,0xde,0xad,0xa9,0xe2,0x9b,0x69,0x6a});
constexpr Guid MF_MT_AUDIO_SAMPLES_PER_SECOND=guid(0x5faeeae7,0x0290,0x4c31,{0x9e,0x8a,0xc5,0x34,0xf6,0x8d,0x9d,0xba});
constexpr Guid MF_MT_AUDIO_BLOCK_ALIGNMENT=guid(0x322de230,0x9eeb,0x43bd,{0xab,0x7a,0xff,0x41,0x22,0x51,0x54,0x1d});
constexpr Guid MF_MT_AUDIO_AVG_BYTES_PER_SECOND=guid(0x1aab75c8,0xcfef,0x451c,{0xab,0x95,0xac,0x03,0x4b,0x8e,0x17,0x31});
constexpr Guid MF_MT_AUDIO_BITS_PER_SAMPLE=guid(0xf2deb57f,0x40fa,0x4764,{0xaa,0x33,0xed,0x4f,0x2d,0x1f,0xf6,0x69});
constexpr Guid MF_MT_AUDIO_CHANNEL_MASK=guid(0x55fb5765,0x644a,0x4caf,{0x84,0x79,0x93,0x89,0x83,0xbb,0x15,0x88});
constexpr Guid MF_MT_COMPRESSED=guid(0x3afd0cee,0x18f2,0x4ba5,{0xa1,0x10,0x8b,0xea,0x50,0x2e,0x1f,0x92});
constexpr Guid MFMediaType_Audio=guid(0x73647561,0x0000,0x0010,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71});
constexpr Guid MFMediaType_Protected=guid(0x7b4b6fe6,0x9d04,0x4494,{0xbe,0x14,0x7e,0x0b,0xd0,0x76,0xc8,0xe4});
constexpr Guid MF_MT_FIXED_SIZE_SAMPLES=guid(0xb8ebefaf,0xb718,0x4e04,{0xb0,0xa9,0x11,0x67,0x75,0xe3,0x32,0x1b});
constexpr Guid MF_MT_SAMPLE_SIZE=guid(0xdad3ab78,0x1990,0x408b,{0xbc,0xe2,0xeb,0xa6,0x73,0xda,0xcc,0x10});
constexpr Guid pcm=guid(1,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid ieee=guid(3,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
struct Method {std::string_view name;unsigned args;std::uint32_t wide{},aggregate{},narrow{};};
constexpr Method common[]={{"QueryInterface",3},{"AddRef",1},{"Release",1}};
constexpr Method methods_Attributes[]={{"A_GetItem",3,0,0,0},{"A_GetItemType",3,0,0,0},{"A_CompareItem",4,0,0,0},{"A_Compare",4,0,0,4},{"A_GetUINT32",3,0,0,0},{"A_GetUINT64",3,0,0,0},{"A_GetDouble",3,0,0,0},{"A_GetGUID",3,0,0,0},{"A_GetStringLength",3,0,0,0},{"A_GetString",5,0,0,8},{"A_GetAllocatedString",4,0,0,0},{"A_GetBlobSize",3,0,0,0},{"A_GetBlob",5,0,0,8},{"A_GetAllocatedBlob",4,0,0,0},{"A_GetUnknown",4,0,0,0},{"A_SetItem",3,0,0,0},{"A_DeleteItem",2,0,0,0},{"A_DeleteAllItems",1,0,0,0},{"A_SetUINT32",3,0,0,4},{"A_SetUINT64",3,4,0,0},{"A_SetDouble",3,4,0,0},{"A_SetGUID",3,0,0,0},{"A_SetString",3,0,0,0},{"A_SetBlob",4,0,0,8},{"A_SetUnknown",3,0,0,0},{"A_LockStore",1,0,0,0},{"A_UnlockStore",1,0,0,0},{"A_GetCount",2,0,0,0},{"A_GetItemByIndex",4,0,0,2},{"A_CopyAllItems",2,0,0,0}};
constexpr Method methods_Buffer[]={{"B_Lock",4,0,0,0},{"B_Unlock",1,0,0,0},{"B_GetCurrentLength",2,0,0,0},{"B_SetCurrentLength",2,0,0,2},{"B_GetMaxLength",2,0,0,0}};
constexpr Method methods_Sample[]={{"S_GetSampleFlags",2,0,0,0},{"S_SetSampleFlags",2,0,0,2},{"S_GetSampleTime",2,0,0,0},{"S_SetSampleTime",2,2,0,0},{"S_GetSampleDuration",2,0,0,0},{"S_SetSampleDuration",2,2,0,0},{"S_GetBufferCount",2,0,0,0},{"S_GetBufferByIndex",3,0,0,2},{"S_ConvertToContiguousBuffer",2,0,0,0},{"S_AddBuffer",2,0,0,0},{"S_RemoveBufferByIndex",2,0,0,2},{"S_RemoveAllBuffers",1,0,0,0},{"S_GetTotalLength",2,0,0,0},{"S_CopyToBuffer",2,0,0,0}};
// 第 6 個方法是 IMFAudioMediaType::GetAudioFormat（已淘汰但仍被使用的介面；音訊媒體類型可由 QueryInterface 取得，與 IMFMediaType 同一張表）。
constexpr Method methods_MediaType[]={{"T_GetMajorType",2,0,0,0},{"T_IsCompressedFormat",2,0,0,0},{"T_IsEqual",3,0,0,0},{"T_GetRepresentation",3,0,2,0},{"T_FreeRepresentation",3,0,2,0},{"T_GetAudioFormat",1,0,0,0},{"T_GetVideoRepresentation",4,0,2,8}};
constexpr Guid iid_AudioMediaType=guid(0x26a0adc3,0xce26,0x4672,{0x93,0x04,0x69,0x55,0x2e,0xdd,0x3f,0xaf});
constexpr Guid iid_VideoMediaType=guid(0xb99f381f,0xa8f9,0x47a2,{0xa5,0xaf,0xca,0x3a,0x22,0x5a,0x38,0x90});
constexpr Method methods_Async[]={{"R_GetState",2,0,0,0},{"R_GetStatus",1,0,0,0},{"R_SetStatus",2,0,0,2},{"R_GetObject",2,0,0,0},{"R_GetStateNoAddRef",1,0,0,0}};
constexpr Method methods_Event[]={{"E_GetType",2,0,0,0},{"E_GetExtendedType",2,0,0,0},{"E_GetStatus",2,0,0,0},{"E_GetValue",2,0,0,0}};
constexpr Method methods_Queue[]={{"Q_GetEvent",3,0,0,2},{"Q_BeginGetEvent",3,0,0,0},{"Q_EndGetEvent",3,0,0,0},{"Q_QueueEvent",2,0,0,0},{"Q_QueueEventParamVar",5,0,0,10},{"Q_QueueEventParamUnk",5,0,0,10},{"Q_Shutdown",1,0,0,0}};
constexpr Method methods_Stream[]={{"D_GetStreamIdentifier",2,0,0,0},{"D_GetMediaTypeHandler",2,0,0,0}};
constexpr Method methods_Presentation[]={{"P_GetStreamDescriptorCount",2,0,0,0},{"P_GetStreamDescriptorByIndex",4,0,0,2},{"P_SelectStream",2,0,0,2},{"P_DeselectStream",2,0,0,2},{"P_Clone",2,0,0,0}};
constexpr Method methods_TypeHandler[]={{"H_IsMediaTypeSupported",3,0,0,0},{"H_GetMediaTypeCount",2,0,0,0},{"H_GetMediaTypeByIndex",3,0,0,2},{"H_SetCurrentMediaType",2,0,0,0},{"H_GetCurrentMediaType",2,0,0,0},{"H_GetMajorType",2,0,0,0}};
constexpr Method methods_Manager[]={{"G_CloseDeviceHandle",2,0,0,0},{"G_GetVideoService",4,0,0,0},{"G_LockDevice",5,0,0,16},{"G_OpenDeviceHandle",2,0,0,0},{"G_ResetDevice",3,0,0,4},{"G_TestDevice",2,0,0,0},{"G_UnlockDevice",3,0,0,4}};
constexpr Method methods_Surface[]={{"X_GetResource",3,0,0,0},{"X_GetSubresourceIndex",2,0,0,0},{"X_GetUnknown",4,0,0,0},{"X_SetUnknown",3,0,0,0}};
constexpr Method methods_Activate[]={{"V_ActivateObject",3,0,0,0},{"V_ShutdownObject",1,0,0,0},{"V_DetachObject",1,0,0,0}};
constexpr Guid iid_TwoD=guid(0x7dc9d5f9,0x9ed9,0x44ec,{0x9b,0xbf,0x06,0x00,0xbb,0x58,0x9f,0xbb});
constexpr Method methods_TwoD[]={{"Y_Lock2D",3,0,0,0},{"Y_Unlock2D",1,0,0,0},{"Y_GetScanline0AndPitch",3,0,0,0},{"Y_IsContiguousFormat",2,0,0,0},{"Y_GetContiguousLength",2,0,0,0},{"Y_ContiguousCopyTo",3,0,0,4},{"Y_ContiguousCopyFrom",3,0,0,4}};
constexpr Guid iid_TwoD2=guid(0x33ae5ea6,0x4316,0x436f,{0x8d,0xdd,0xd7,0x3d,0x22,0xf8,0x29,0xec});
constexpr Method methods_TwoD2[]={{"Y_Lock2D",3,0,0,0},{"Y_Unlock2D",1,0,0,0},{"Y_GetScanline0AndPitch",3,0,0,0},{"Y_IsContiguousFormat",2,0,0,0},{"Y_GetContiguousLength",2,0,0,0},{"Y_ContiguousCopyTo",3,0,0,4},{"Y_ContiguousCopyFrom",3,0,0,4},{"Y_Lock2DSize",6,0,0,2},{"Y_Copy2DTo",2,0,0,0}};
constexpr Guid iid_Transform=guid(0xbf94c121,0x5b05,0x4e6f,{0x80,0x0,0xba,0x59,0x89,0x61,0x41,0x4d});
constexpr Method methods_Transform[]={{"F_GetStreamLimits",5,0,0,0},{"F_GetStreamCount",3,0,0,0},{"F_GetStreamIDs",5,0,0,10},{"F_GetInputStreamInfo",3,0,0,2},{"F_GetOutputStreamInfo",3,0,0,2},{"F_GetAttributes",2,0,0,0},{"F_GetInputStreamAttributes",3,0,0,2},{"F_GetOutputStreamAttributes",3,0,0,2},{"F_DeleteInputStream",2,0,0,2},{"F_AddInputStreams",3,0,0,2},{"F_GetInputAvailableType",4,0,0,6},{"F_GetOutputAvailableType",4,0,0,6},{"F_SetInputType",4,0,0,10},{"F_SetOutputType",4,0,0,10},{"F_GetInputCurrentType",3,0,0,2},{"F_GetOutputCurrentType",3,0,0,2},{"F_GetInputStatus",3,0,0,2},{"F_GetOutputStatus",2,0,0,0},{"F_SetOutputBounds",3,6,0,0},{"F_ProcessEvent",3,0,0,2},{"F_ProcessMessage",3,0,0,2},{"F_ProcessInput",4,0,0,10},{"F_ProcessOutput",5,0,0,6}};
constexpr Guid iid_Generator=guid(0x2cd0bd52,0xbcd5,0x4b89,{0xb6,0x2c,0xea,0xdc,0xc,0x3,0x1e,0x7d});
constexpr Method methods_Generator[]={{"Q_GetEvent",3,0,0,2},{"Q_BeginGetEvent",3,0,0,0},{"Q_EndGetEvent",3,0,0,0},{"Q_QueueEventParamVar",5,0,0,10}};
constexpr Guid iid_Shutdown=guid(0x97ec2ea4,0xe42,0x4937,{0x97,0xac,0x9d,0x6d,0x32,0x88,0x24,0xe1});
constexpr Method methods_Shutdown[]={{"Z_Shutdown",1,0,0,0},{"Z_GetShutdownStatus",2,0,0,0}};
constexpr Guid iid_Source=guid(0x279a808d,0xaec7,0x40c8,{0x9c,0x6b,0xa6,0xb4,0x92,0xc7,0x8a,0x66});
constexpr Method methods_Source[]={{"Q_GetEvent",3,0,0,2},{"Q_BeginGetEvent",3,0,0,0},{"Q_EndGetEvent",3,0,0,0},{"Q_QueueEventParamVar",5,0,0,10},{"C_GetCharacteristics",2,0,0,0},{"C_CreatePresentationDescriptor",2,0,0,0},{"C_Start",4,0,0,0},{"C_Stop",1,0,0,0},{"C_Pause",1,0,0,0},{"C_Shutdown",1,0,0,0}};
constexpr Guid iid_MediaStream=guid(0xd182108f,0x4ec6,0x443f,{0xaa,0x42,0xa7,0x11,0x6,0xec,0x82,0x5f});
constexpr Method methods_MediaStream[]={{"Q_GetEvent",3,0,0,2},{"Q_BeginGetEvent",3,0,0,0},{"Q_EndGetEvent",3,0,0,0},{"Q_QueueEventParamVar",5,0,0,10},{"W_GetMediaSource",2,0,0,0},{"W_GetStreamDescriptor",2,0,0,0},{"W_RequestSample",2,0,0,0}};
constexpr Guid iid_Resolver=guid(0xfbe5a32d,0xa497,0x4b61,{0xbb,0x85,0x97,0xb1,0xa8,0x48,0xa6,0xe3});
constexpr Method methods_Resolver[]={{"O_CreateObjectFromURL",6,0,0,4},{"O_CreateObjectFromByteStream",7,0,0,8},{"O_BeginCreateObjectFromURL",7,0,0,4},{"O_EndCreateObjectFromURL",4},{"O_BeginCreateObjectFromByteStream",8,0,0,8},{"O_EndCreateObjectFromByteStream",4},{"O_CancelObjectCreation",2}};
constexpr Guid MF_PD_DURATION=guid(0x6c990d33,0xbb8e,0x477a,{0x85,0x98,0x0d,0x5d,0x96,0xfc,0xd8,0x8a});
constexpr Guid iid_ByteStream=guid(0xad4c1b00,0x4bf7,0x422f,{0x91,0x75,0x75,0x66,0x93,0xd9,0x13,0x0d});
constexpr Method methods_ByteStream[]={{"J_GetCapabilities",2},{"J_GetLength",2},{"J_SetLength",2,2},{"J_GetCurrentPosition",2},{"J_SetCurrentPosition",2,2},{"J_IsEndOfStream",2},{"J_Read",4,0,0,4},{"J_BeginRead",5,0,0,4},{"J_EndRead",3},{"J_Write",4,0,0,4},{"J_BeginWrite",5,0,0,4},{"J_EndWrite",3},{"J_Seek",5,4,0,10},{"J_Flush",1},{"J_Close",1}};
// MFCreateStreamOnMFByteStream 的 IStream 包裝；方法順序即 IStream vtable（接在 IUnknown 之後）。
// DMO 的 IMediaBuffer（MFCreateLegacyMediaBufferOnMFMediaBuffer）。
constexpr Guid iid_LegacyBuffer=guid(0x59eff8b9,0x938c,0x4a26,{0x82,0xf2,0x95,0xcb,0x84,0xcd,0xc8,0x37});
constexpr Method methods_LegacyBuffer[]={{"K_SetLength",2,0,0,2},{"K_GetMaxLength",2,0,0,0},{"K_GetBufferAndLength",3,0,0,0}};
// IMFPluginControl／IMFPluginControl2（MFGetPluginControl）。
constexpr Guid iid_PluginControl=guid(0x5c6c44bf,0x1db6,0x435b,{0x92,0x49,0xe8,0xcd,0x10,0xfd,0xec,0x96});
constexpr Guid iid_PluginControl2=guid(0xc6982083,0x3ddc,0x45cb,{0xaf,0x5e,0x0f,0x7a,0x8c,0xe4,0xde,0x77});
constexpr Method methods_PluginControl[]={{"PC_GetPreferredClsid",4,0,0,2},{"PC_GetPreferredClsidByIndex",5,0,0,6},{"PC_SetPreferredClsid",4,0,0,2},{"PC_IsDisabled",3,0,0,2},
    {"PC_GetDisabledByIndex",4,0,0,6},{"PC_SetDisabled",4,0,0,0xa},{"PC_SetPolicy",2,0,0,2}};
// IMFPresentationTimeSource（IMFClock 的方法之後是 GetUnderlyingClock）與 IMFClockStateSink（MFCreateSystemTimeSource）。
constexpr Guid iid_TimeSource=guid(0x7ff12cce,0xf76f,0x41c2,{0x86,0x3b,0x16,0x66,0xc8,0xe5,0xe1,0x39});
constexpr Guid iid_StateSink=guid(0xf6696e82,0x74f7,0x4f3d,{0xa1,0x78,0x8a,0x5e,0x09,0xc3,0x65,0x9f});
constexpr Method methods_TimeSource[]={{"TS_GetClockCharacteristics",2},{"TS_GetCorrelatedTime",4,0,0,2},{"TS_GetContinuityKey",2},{"TS_GetState",3,0,0,2},{"TS_GetProperties",2},{"TS_GetUnderlyingClock",2}};
constexpr Guid iid_ClockRateMatch=guid(0x828e7c7e,0x84f2,0x4b45,{0x8c,0xee,0x5b,0xb3,0xd8,0x27,0xfc,0xf5});
constexpr Method methods_ClockRateMatch[]={{"TS_AdjustSpeed",3,6},{"TS_ResetSpeed",1}};
constexpr Method methods_StateSink[]={{"SS_OnClockStart",3,6},{"SS_OnClockStop",2,2},{"SS_OnClockPause",2,2},{"SS_OnClockRestart",2,2},{"SS_OnClockSetRate",3,2}};
// IMFTrackedSample（MFCreateTrackedSample）與 IMFVideoSampleAllocatorEx／IMFVideoSampleAllocatorCallback（MFCreateVideoSampleAllocatorEx）。
constexpr Guid iid_TrackedSample=guid(0x245bf8e9,0x0755,0x40f7,{0x88,0xa5,0xae,0x0f,0x18,0xd5,0x5e,0x17});
constexpr Guid iid_TranscodeProfile=guid(0x4adfdba3,0x7ab0,0x4953,{0xa6,0x2b,0x46,0x1e,0x7f,0xf3,0xda,0x1e});
constexpr Method methods_TranscodeProfile[]={
    {"Profile_SetAudioAttributes",2}, {"Profile_GetAudioAttributes",2},
    {"Profile_SetVideoAttributes",2}, {"Profile_GetVideoAttributes",2},
    {"Profile_SetContainerAttributes",2}, {"Profile_GetContainerAttributes",2}
};
// ASF 設定檔家族（wmcontainer.h）：IMFASFContentInfo、IMFASFProfile／IMFASFStreamConfig（都繼承 IMFAttributes）、IMFASFMutualExclusion。
// IMFASFStreamPrioritization 在 Windows 沒有實作（設定檔的相關方法回傳 E_NOTIMPL），不建立物件。
constexpr Guid iid_AsfContentInfo=guid(0xb1dca5cd,0xd5da,0x4451,{0x8e,0x9e,0xdb,0x5c,0x59,0x91,0x4e,0xad});
constexpr Guid iid_AsfProfile=guid(0xd267bf6a,0x028b,0x4e0d,{0x90,0x3d,0x43,0xf0,0xef,0x82,0xd0,0xd4});
constexpr Guid iid_AsfStreamConfig=guid(0x9e8ae8d2,0xdbbd,0x4200,{0x9a,0xca,0x06,0xe6,0xdf,0x48,0x49,0x13});
constexpr Guid iid_AsfMutex=guid(0x12558291,0xe399,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab});
constexpr Method methods_AsfContentInfo[]={
    {"CI_GetHeaderSize",3},{"CI_ParseHeader",3,4},{"CI_GenerateHeader",3},{"CI_GetProfile",2},{"CI_SetProfile",2},
    {"CI_GeneratePresentationDescriptor",2},{"CI_GetEncodingConfigurationPropertyStore",3,0,0,2}};
constexpr Method methods_AsfProfile[]={
    {"PF_GetStreamCount",2},{"PF_GetStream",4,0,0,2},{"PF_GetStreamByNumber",3,0,0,2},{"PF_SetStream",2},{"PF_RemoveStream",2,0,0,2},
    {"PF_CreateStream",3},{"PF_GetMutualExclusionCount",2},{"PF_GetMutualExclusion",3,0,0,2},{"PF_AddMutualExclusion",2},
    {"PF_RemoveMutualExclusion",2,0,0,2},{"PF_CreateMutualExclusion",2},{"PF_GetStreamPrioritization",2},{"PF_AddStreamPrioritization",2},
    {"PF_RemoveStreamPrioritization",1},{"PF_CreateStreamPrioritization",2},{"PF_Clone",2}};
constexpr Method methods_AsfStreamConfig[]={
    {"ST_GetStreamType",2},{"ST_GetStreamNumber",1},{"ST_SetStreamNumber",2,0,0,2},{"ST_GetMediaType",2},{"ST_SetMediaType",2},
    {"ST_GetPayloadExtensionCount",2},{"ST_GetPayloadExtension",6,0,0,2},{"ST_AddPayloadExtension",5,0,2,0x14},
    {"ST_RemoveAllPayloadExtensions",1},{"ST_Clone",2}};
constexpr Method methods_AsfMutex[]={
    {"MX_GetType",2},{"MX_SetType",2},{"MX_GetRecordCount",2},{"MX_GetStreamsForRecord",4,0,0,2},{"MX_AddStreamForRecord",3,0,0,6},
    {"MX_RemoveStreamFromRecord",3,0,0,6},{"MX_RemoveRecord",2,0,0,2},{"MX_AddRecord",2},{"MX_Clone",2}};
constexpr Guid iid_AsfSplitter=guid(0x12558295,0xe399,0x11d5,{0xbc,0x2a,0x00,0xb0,0xd0,0xf3,0xf4,0xab});
constexpr Guid iid_AsfMultiplexer=guid(0x57bdd80a,0x9b38,0x4838,{0xb7,0x37,0xc5,0x8f,0x67,0x0d,0x7d,0x4f});
constexpr Method methods_AsfMultiplexer[]={
    {"MU_Initialize",2},{"MU_SetFlags",2,0,0,2},{"MU_GetFlags",2},{"MU_ProcessSample",4,8,0,2},{"MU_GetNextPacket",3},{"MU_Flush",1},
    {"MU_End",2},{"MU_GetStatistics",3,0,0,2},{"MU_SetSyncTolerance",2,0,0,2}};
constexpr Guid iid_AsfIndexer=guid(0x53590f48,0xdc3b,0x4297,{0x81,0x3f,0x78,0x77,0x61,0xad,0x7b,0x3e});
constexpr Method methods_AsfIndexer[]={
    {"IX_SetFlags",2,0,0,2},{"IX_GetFlags",2},{"IX_Initialize",2},{"IX_GetIndexPosition",3},{"IX_SetIndexByteStreams",3,0,0,4},
    {"IX_GetIndexByteStreamCount",2},{"IX_GetIndexStatus",5},{"IX_SetIndexStatus",4,0,0,12},{"IX_GetSeekPositionForValue",6},
    {"IX_GenerateIndexEntries",2},{"IX_CommitIndex",2},{"IX_GetIndexWriteSpace",2},{"IX_GetCompletedIndex",3,4}};
constexpr Guid iid_AsfSelector=guid(0xd01bad4a,0x4fa0,0x4a60,{0x93,0x49,0xc2,0x7e,0x62,0xda,0x9d,0x41});
constexpr Method methods_AsfSplitter[]={
    {"SP_Initialize",2},{"SP_SetFlags",2,0,0,2},{"SP_GetFlags",2},{"SP_SelectStreams",3,0,0,4},{"SP_GetSelectedStreams",3},
    {"SP_ParseData",4,0,0,12},{"SP_GetNextSample",4},{"SP_Flush",1},{"SP_GetLastSendTime",2}};
constexpr Method methods_AsfSelector[]={
    {"SL_GetStreamCount",2},{"SL_GetOutputCount",2},{"SL_GetOutputStreamCount",3,0,0,2},{"SL_GetOutputStreamNumbers",3,0,0,2},
    {"SL_GetOutputFromStream",3,0,0,2},{"SL_GetOutputOverride",3,0,0,2},{"SL_SetOutputOverride",3,0,0,6},{"SL_GetOutputMutexCount",3,0,0,2},
    {"SL_GetOutputMutex",4,0,0,6},{"SL_SetOutputMutexSelection",4,0,0,14},{"SL_GetBandwidthStepCount",2},{"SL_GetBandwidthStep",5,0,0,2},
    {"SL_BitrateToStepNumber",3,0,0,2},{"SL_SetStreamSelectorFlags",2,0,0,2}};
constexpr Guid iid_DesiredSample=guid(0x56c294d0,0x753e,0x4260,{0x8d,0x61,0xa3,0xd8,0x82,0x0b,0x1d,0x54});
constexpr Method methods_DesiredSample[]={{"Desired_GetTimeAndDuration",3},{"Desired_SetTimeAndDuration",3,6},{"Desired_Clear",1}};
constexpr Method methods_TrackedSample[]={{"TK_SetAllocator",3}};
constexpr Guid iid_SampleAllocator=guid(0x86cbc910,0xe533,0x4751,{0x8e,0x3b,0xf1,0x9b,0x5b,0x80,0x6a,0x03});
constexpr Guid iid_SampleAllocatorEx=guid(0x545b3a48,0x3283,0x4f62,{0x86,0x6f,0xa6,0x2d,0x8f,0x59,0x8f,0x9f});
constexpr Method methods_SampleAllocator[]={{"SA_SetDirectXManager",2},{"SA_UninitializeSampleAllocator",1},{"SA_InitializeSampleAllocator",3,0,0,2},{"SA_AllocateSample",2},
    {"SA_InitializeSampleAllocatorEx",5,0,0,6}};
constexpr Guid iid_AllocatorCallback=guid(0x992388b4,0x3372,0x4f67,{0x8b,0x6f,0xc8,0x4c,0x07,0x1f,0x47,0x51});
constexpr Method methods_AllocatorCallback[]={{"SC_SetCallback",2},{"SC_GetFreeSampleCount",2}};
// 本引擎實作、交給客體 scheme／byte stream handler 的 IMFAsyncCallback（MFRegisterLocalSchemeHandler／MFRegisterLocalByteStreamHandler）。
constexpr Guid iid_HostCallback=guid(0xa27003cf,0x2354,0x4f2a,{0x8d,0x6a,0xab,0x7c,0xff,0x15,0x43,0x7e});
constexpr Method methods_HostCallback[]={{"HB_GetParameters",3},{"HB_Invoke",2}};
constexpr Guid iid_SchemeHandler=guid(0x6d4c7b74,0x52a0,0x4bb7,{0xb0,0xdb,0x55,0xf2,0x9f,0x47,0xa6,0x68});
constexpr Guid iid_ByteStreamHandler=guid(0xbb420aa4,0x765b,0x4a1f,{0x91,0xfe,0xd6,0xa8,0xa1,0x43,0x92,0x4c});
// MFCreateD3D12SynchronizationObject：IMFD3D12SynchronizationObjectCommands 與 IMFD3D12SynchronizationObject。
constexpr Guid iid_D3D12SyncCommands=guid(0x09d0f835,0x92ff,0x4e53,{0x8e,0xfa,0x40,0xfa,0xa5,0x51,0xf2,0x33});
constexpr Guid iid_D3D12SyncObject=guid(0x802302b0,0x82de,0x45e1,{0xb4,0x21,0xf1,0x9e,0xe5,0xbd,0xaf,0x23});
constexpr Method methods_D3D12Sync[]={{"DS_EnqueueResourceReady",2},{"DS_EnqueueResourceReadyWait",2},{"DS_SignalEventOnResourceReady",2},{"DS_EnqueueResourceRelease",2}};
constexpr Method methods_D3D12SyncObject[]={{"DO_SignalEventOnFinalResourceRelease",2},{"DO_Reset",1}};
constexpr Guid iid_ComStream=guid(0x0000000c,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr Guid iid_SequentialStream=guid(0x0c733a30,0x2a1c,0x11ce,{0xad,0xe5,0x00,0xaa,0x00,0x44,0x77,0x3d});
constexpr Method methods_ComStream[]={{"KS_Read",4,0,0,4},{"KS_Write",4,0,0,4},{"KS_Seek",4,2,0,4},{"KS_SetSize",2,2},{"KS_CopyTo",5,4},{"KS_Commit",2,0,0,2},{"KS_Revert",1},{"KS_LockRegion",4,6,0,8},{"KS_UnlockRegion",4,6,0,8},{"KS_Stat",3,0,0,4},{"KS_Clone",2}};
constexpr Guid iid_Writer=guid(0x3137f1cd,0xfe5e,0x4805,{0xa5,0xd8,0xfb,0x47,0x74,0x48,0xcb,0x3d});
constexpr Guid MF_TRANSCODE_CONTAINERTYPE=guid(0x150ff23f,0x4abc,0x478b,{0xac,0x4f,0xe1,0x91,0x6f,0xba,0x1c,0xca});
constexpr Guid MFTranscodeContainerType_WAVE=guid(0x64c3453c,0x0f26,0x4741,{0xbe,0x63,0x87,0xbd,0xf8,0xbb,0x93,0x5b});
constexpr Guid MFTranscodeContainerType_MPEG4=guid(0xdc6cd05d,0xb9d0,0x40ef,{0xbd,0x35,0xfa,0x62,0x2c,0x1a,0xb2,0x8a});
constexpr Guid MF_SINK_WRITER_ASYNC_CALLBACK=guid(0x48cb183e,0x7b0b,0x46f4,{0x82,0x2e,0x5e,0x1d,0x2d,0xda,0x43,0x54});
constexpr Method methods_Writer[]={{"I_AddStream",3},{"I_SetInputMediaType",4,0,0,2},{"I_BeginWriting",1},{"I_WriteSample",3,0,0,2},{"I_SendStreamTick",3,4,0,2},{"I_PlaceMarker",3,0,0,2},{"I_NotifyEndOfSegment",2,0,0,2},{"I_Flush",2,0,0,2},{"I_Finalize",1},{"I_GetServiceForStream",5,0,0,2},{"I_GetStatistics",3,0,0,2}};
constexpr Guid iid_ReaderEx=guid(0x7b981cf0,0x560e,0x4116,{0x98,0x75,0xb0,0x99,0x89,0x5f,0x23,0xd7});
// IMFSourceReaderEx 的四個方法接在 IMFSourceReader 之後，兩個介面共用同一張表。
constexpr Guid iid_Reader=guid(0x70ae66f2,0xc809,0x4e4f,{0x89,0x15,0xbd,0xcb,0x40,0x6b,0x79,0x93});
constexpr Method methods_Reader[]={{"L_GetStreamSelection",3,0,0,2},{"L_SetStreamSelection",3,0,0,6},{"L_GetNativeMediaType",4,0,0,6},{"L_GetCurrentMediaType",3,0,0,2},{"L_SetCurrentMediaType",4,0,0,2},{"L_SetCurrentPosition",3,0,0,0},{"L_ReadSample",7,0,0,6},{"L_Flush",2,0,0,2},{"L_GetServiceForStream",5,0,0,2},{"L_GetPresentationAttribute",4,0,0,2},
    {"L_SetNativeMediaType",4,0,0,2},{"L_AddTransformForStream",3,0,0,2},{"L_RemoveAllTransformsForStream",2,0,0,2},{"L_GetTransformForStream",5,0,0,6}};
constexpr Guid MFMediaType_Video=guid(0x73646976,0x0,0x10,{0x80,0x0,0x0,0xaa,0x0,0x38,0x9b,0x71});
constexpr Guid MFT_CATEGORY_VIDEO_DECODER=guid(0xd6c02d4b,0x6833,0x45b4,{0x97,0x1a,0x5,0xa4,0xb0,0x4b,0xab,0x91});
constexpr Guid MF_MT_FRAME_SIZE=guid(0x1652c33d,0xd6b2,0x4012,{0xb8,0x34,0x72,0x3,0x8,0x49,0xa3,0x7d});
constexpr Guid MF_MT_FRAME_RATE=guid(0xc459a2e8,0x3d2c,0x4e44,{0xb1,0x32,0xfe,0xe5,0x15,0x6c,0x7b,0xb0});
constexpr Guid MF_MT_DEFAULT_STRIDE=guid(0x644b4e48,0x1e02,0x4516,{0xb0,0xeb,0xc0,0x1c,0xa9,0xd4,0x9a,0xc6});
constexpr Guid MF_MT_MPEG_SEQUENCE_HEADER=guid(0x3c036de7,0x3ad0,0x4c9e,{0x92,0x16,0xee,0x6d,0x6a,0xc2,0x1c,0xb3});
constexpr Guid MF_TRANSFORM_ASYNC=guid(0xf81a699a,0x649a,0x497d,{0x8c,0x73,0x29,0xf8,0xfe,0xd6,0xad,0x7a});
constexpr Guid MF_TRANSFORM_ASYNC_UNLOCK=guid(0xe5666d6b,0x3422,0x4eb6,{0xa4,0x21,0xda,0x7d,0xb1,0xf8,0xe2,0x7});
constexpr Guid MFT_TRANSFORM_CLSID_Attribute=guid(0x6821c42b,0x65a4,0x4e82,{0x99,0xbc,0x9a,0x88,0x20,0x5e,0xcd,0xc});
constexpr Guid MFT_FRIENDLY_NAME_Attribute=guid(0x314ffbae,0x5b41,0x4c95,{0x9c,0x19,0x4e,0x7d,0x58,0x6f,0xac,0xe3});
constexpr Guid MFT_INPUT_TYPES_Attributes=guid(0x4276c9b1,0x759d,0x4bf3,{0x9c,0xd0,0xd,0x72,0x3d,0x13,0x8f,0x96});
constexpr Guid MFT_OUTPUT_TYPES_Attributes=guid(0x8eae8cf3,0xa44f,0x4306,{0xba,0x5c,0xbf,0x5d,0xda,0x24,0x28,0x18});
constexpr Guid MFT_ENUM_HARDWARE_URL_Attribute=guid(0x2fb866ac,0xb078,0x4942,{0xab,0x6c,0x0,0x3d,0x5,0xcd,0xa6,0x74});
constexpr Guid MFT_ENUM_HARDWARE_VENDOR_ID_Attribute=guid(0x3aecb0cc,0x35b,0x4bcc,{0x81,0x85,0x2b,0x8d,0x55,0x1e,0xf3,0xaf});
constexpr Guid MF_EVENT_MFT_INPUT_STREAM_ID=guid(0xf29c2cca,0x7ae6,0x42d2,{0xb2,0x84,0xbf,0x83,0x7c,0xc8,0x74,0xe2});
constexpr Guid MF_EVENT_MFT_CONTEXT=guid(0xb7cd31f1,0x899e,0x4b41,{0x80,0xc9,0x26,0xa8,0x96,0xd3,0x29,0x77});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE=guid(0xc60ac5fe,0x252a,0x478f,{0xa0,0xef,0xbc,0x8f,0xa5,0xf7,0xca,0xd3});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID=guid(0x14dd9a1c,0x7cff,0x41be,{0xb1,0xb9,0xba,0x1a,0xc6,0xec,0xb5,0x71});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID=guid(0x8ac3587a,0x4ae7,0x42d8,{0x99,0xe0,0xa,0x60,0x13,0xee,0xf9,0xf});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID=guid(0x30da9258,0xfeb9,0x47a7,{0xa4,0x53,0x76,0x3a,0x7a,0x8e,0x1c,0x5f});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ROLE=guid(0xbc9d118e,0x8c67,0x4a18,{0x85,0xd4,0x12,0xd3,0x0,0x40,0x5,0x52});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK=guid(0x58f0aad8,0x22bf,0x4f8a,{0xbb,0x3d,0xd2,0xc4,0x97,0x8c,0x6e,0x2f});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME=guid(0x60d0e559,0x52f8,0x4fa2,{0xbb,0xce,0xac,0xdb,0x34,0xa8,0xec,0x1});
constexpr Guid MF_DEVSOURCE_ATTRIBUTE_MEDIA_TYPE=guid(0x56a819ca,0xc78,0x4de4,{0xa0,0xa7,0x3d,0xda,0xba,0xf,0x24,0xd4});
constexpr Guid MF_SOURCE_READER_D3D_MANAGER=guid(0xec822da2,0xe1e9,0x4b29,{0xa0,0xd8,0x56,0x3c,0x71,0x9f,0x52,0x69});
constexpr Guid MF_SOURCE_READER_D3D11_BIND_FLAGS=guid(0x33f3197b,0xf73a,0x4e14,{0x8d,0x85,0x0e,0x4c,0x43,0x68,0x78,0x8d});
constexpr Guid MF_SOURCE_READER_DISABLE_DXVA=guid(0xaa456cfd,0x3943,0x4a1e,{0xa7,0x7d,0x18,0x38,0xc0,0xea,0x2e,0x35});
constexpr Guid MF_SA_MINIMUM_OUTPUT_SAMPLE_COUNT=guid(0x851745d5,0xc3d6,0x476d,{0x95,0x27,0x49,0x8e,0xf2,0xd1,0x0d,0x18});
constexpr Guid MF_SA_D3D11_AWARE=guid(0x206b4fc8,0xfcf9,0x4c51,{0xaf,0xe3,0x97,0x64,0x36,0x9e,0x33,0xa0});
constexpr Guid MF_SA_D3D_AWARE=guid(0xeaa35c29,0x775e,0x488e,{0x9b,0x61,0xb3,0x28,0x3e,0x49,0x58,0x3b});
constexpr Guid MF_SOURCE_READER_ASYNC_CALLBACK=guid(0x1e3dbeac,0xbb43,0x4c35,{0xb5,0x7,0xcd,0x64,0x44,0x64,0xc9,0x65});
constexpr Guid MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN=guid(0x56b67165,0x219e,0x456d,{0xa2,0x2e,0x2d,0x30,0x4,0xc7,0xfe,0x56});
constexpr Guid MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS=guid(0x6d23f5c8,0xc5d7,0x4a9b,{0x99,0x71,0x5d,0x11,0xf8,0xbc,0xa8,0x80});
constexpr Guid MFSampleExtension_Token=guid(0x8294da66,0xf328,0x4805,{0xb5,0x51,0x0,0xde,0xb4,0xc5,0x7a,0x61});
constexpr Guid MFSampleExtension_Discontinuity=guid(0x9cdf01d9,0xa0f0,0x43ba,{0xb0,0x77,0xea,0xa0,0x6c,0xbd,0x72,0x8a});
constexpr Guid h264=guid(0x34363248,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid nv12=guid(0x3231564e,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid MFT_CATEGORY_AUDIO_ENCODER=guid(0x91c64bd0,0xf91e,0x4d8c,{0x92,0x76,0xdb,0x24,0x82,0x79,0xd9,0x75});
constexpr Guid MFT_CATEGORY_VIDEO_ENCODER=guid(0xf79eac7d,0xe545,0x4387,{0xbd,0xee,0xd6,0x47,0xd7,0xbd,0xe4,0x2a});
constexpr Guid MF_MT_AVG_BITRATE=guid(0x20332624,0xfb0d,0x4d9e,{0xbd,0x0d,0xcb,0xf6,0x78,0x6c,0x10,0x2e});
constexpr Guid MF_MT_INTERLACE_MODE=guid(0xe2724bb8,0xe676,0x4806,{0xb4,0xb2,0xa8,0xd6,0xef,0xb4,0x4c,0xcd});
constexpr Guid MF_MT_MPEG2_PROFILE=guid(0xad76a80b,0x2d5c,0x4e0b,{0xb3,0x75,0x64,0xe5,0x20,0x13,0x70,0x36});
constexpr Guid MF_MT_MPEG2_LEVEL=guid(0x96f66574,0x11c5,0x4015,{0x86,0x66,0xbf,0xf5,0x16,0x43,0x6d,0xa7});
constexpr Guid MF_MT_PIXEL_ASPECT_RATIO=guid(0xc6376a1e,0x8d0a,0x4027,{0xbe,0x45,0x6d,0x9a,0x0a,0xd3,0x9b,0xb6});
constexpr Guid MFSampleExtension_CleanPoint=guid(0x9cdf01d8,0xa0f0,0x43ba,{0xb0,0x77,0xea,0xa0,0x6c,0xbd,0x72,0x8a});
constexpr Guid MFSampleExtension_DecodeTimestamp=guid(0x73a954d4,0x9e2,0x4861,{0xbe,0xfc,0x94,0xbd,0x97,0xc0,0x8e,0x6e});
constexpr Guid native_h264_encoder=guid(0x8a33afc7,0x18db,0x4b95,{0xaa,0x51,0x40,0xb4,0x68,0xe9,0x12,0x8a});
constexpr Guid native_h264=guid(0x189f281a,0xad94,0x4bf7,{0xb4,0x45,0x3a,0xda,0x7e,0x9d,0x43,0xcb});
constexpr Guid iid_Topology=guid(0x83cf873a,0xf6da,0x4bc8,{0x82,0x3f,0xba,0xcf,0xd5,0x5d,0xc4,0x33});
constexpr Method methods_Topology[]={{"TP_GetTopologyID",2},{"TP_AddNode",2},{"TP_RemoveNode",2},{"TP_GetNodeCount",2},{"TP_GetNode",3,0,0,2},{"TP_Clear",1},{"TP_CloneFrom",2},{"TP_GetNodeByID",3,2},{"TP_GetSourceNodeCollection",2},{"TP_GetOutputNodeCollection",2}};
constexpr Guid iid_TopologyNode=guid(0x83cf873a,0xf6da,0x4bc8,{0x82,0x3f,0xba,0xcf,0xd5,0x5d,0xc4,0x30});
constexpr Method methods_TopologyNode[]={{"TN_SetObject",2},{"TN_GetObject",2},{"TN_GetNodeType",2},{"TN_GetTopoNodeID",2},{"TN_SetTopoNodeID",2,2},{"TN_GetInputCount",2},{"TN_GetOutputCount",2},{"TN_ConnectOutput",4,0,0,10},{"TN_DisconnectOutput",2,0,0,2},{"TN_GetInput",4,0,0,2},{"TN_GetOutput",4,0,0,2},{"TN_SetOutputPrefType",3,0,0,2},{"TN_GetOutputPrefType",3,0,0,2},{"TN_SetInputPrefType",3,0,0,2},{"TN_GetInputPrefType",3,0,0,2},{"TN_CloneFrom",2}};
constexpr Guid iid_Session=guid(0x90377834,0x21d0,0x4dee,{0x82,0x14,0xba,0x2e,0x3e,0x6c,0x11,0x27});
constexpr Method methods_Session[]={{"Q_GetEvent",3,0,0,2},{"Q_BeginGetEvent",3,0,0,0},{"Q_EndGetEvent",3,0,0,0},{"Q_QueueEventParamVar",5,0,0,10},{"MS_SetTopology",3,0,0,2},{"MS_ClearTopologies",1},{"MS_Start",3},{"MS_Pause",1},{"MS_Stop",1},{"MS_Close",1},{"MS_Shutdown",1},{"MS_GetClock",2},{"MS_GetSessionCapabilities",2},{"MS_GetFullTopology",4,4,0,2}};
constexpr Guid iid_Clock=guid(0x2eb1e945,0x18b8,0x4139,{0x9b,0x1a,0xd5,0xd5,0x84,0x81,0x85,0x30});
constexpr Guid iid_PresentationClock=guid(0x868ce85c,0x8ea9,0x4f55,{0xab,0x82,0xb0,0x09,0xa9,0x10,0xa8,0x05});
constexpr Method methods_Clock[]={{"CK_GetClockCharacteristics",2},{"CK_GetCorrelatedTime",4,0,0,2},{"CK_GetContinuityKey",2},{"CK_GetState",3,0,0,2},{"CK_GetProperties",2},{"CK_SetTimeSource",2},{"CK_GetTimeSource",2},{"CK_GetTime",2},{"CK_AddClockStateSink",2},{"CK_RemoveClockStateSink",2},{"CK_Start",2,2},{"CK_Stop",1},{"CK_Pause",1}};
constexpr Guid iid_RateControl=guid(0x88ddcd21,0x03c3,0x4275,{0x91,0xed,0x55,0xee,0x39,0x29,0x32,0x8f});
constexpr Method methods_RateControl[]={{"RC_SetRate",3,0,0,2},{"RC_GetRate",3}};
constexpr Guid iid_RateSupport=guid(0x0a9ccdbc,0xd797,0x4563,{0x96,0x67,0x94,0xec,0x5d,0x79,0x29,0x2d});
constexpr Method methods_RateSupport[]={{"RS_GetSlowestRate",4,0,0,6},{"RS_GetFastestRate",4,0,0,6},{"RS_IsRateSupported",4,0,0,2}};
constexpr Guid iid_Collection=guid(0x5bc8a76b,0x869a,0x46a3,{0x9b,0x03,0xfa,0x21,0x8a,0x66,0xae,0xbe});
constexpr Method methods_Collection[]={{"CL_GetElementCount",2},{"CL_GetElement",3,0,0,2},{"CL_AddElement",2},{"CL_RemoveElement",3,0,0,2},{"CL_InsertElementAt",3,0,0,2},{"CL_RemoveAllElements",1}};
// MFCreateDXSurfaceBuffer：IDirect3DSurface9 與 MR_BUFFER_SERVICE。
constexpr Guid iid_D3D9DeviceManager=guid(0xa0cade0f,0x06d5,0x4cf4,{0xa1,0xc7,0xf3,0xcd,0xd7,0x25,0xaa,0x75});
constexpr Guid iid_D3D9Surface=guid(0x0cfbaf3a,0x9ff6,0x429a,{0x99,0xb3,0xa2,0x79,0x6a,0xf8,0xb8,0x9b});
constexpr Guid MR_BUFFER_SERVICE=guid(0xa562248c,0x9ac6,0x4ffc,{0x9f,0xba,0x3a,0xf8,0xf8,0xad,0x1a,0x4d});
constexpr Guid iid_GetService=guid(0xfa993888,0x4383,0x415a,{0xa9,0x30,0xdd,0x47,0x2a,0x8c,0xf6,0xf7});
constexpr Method methods_GetService[]={{"GS_GetService",4}};
constexpr Guid iid_SimpleVolume=guid(0x089edf13,0xcf71,0x4338,{0x8d,0x13,0x9e,0x56,0x9d,0xbd,0xc3,0x19});
constexpr Method methods_SimpleVolume[]={{"SV_SetMasterVolume",2},{"SV_GetMasterVolume",2},{"SV_SetMute",2,0,0,2},{"SV_GetMute",2}};
constexpr Guid iid_StreamVolume=guid(0x76b1bbdb,0x4ec8,0x4f36,{0xb1,0x06,0x70,0xa9,0x31,0x6d,0xf5,0x93});
constexpr Method methods_StreamVolume[]={{"AV_GetChannelCount",2},{"AV_SetChannelVolume",3,0,0,2},{"AV_GetChannelVolume",3,0,0,2},{"AV_SetAllVolumes",3,0,0,2},{"AV_GetAllVolumes",3,0,0,2}};
// IMFClockStateSink 與 IMFSampleGrabberSinkCallback 的客體 vtable 槽位。
inline constexpr unsigned sink_clock_start=3,sink_clock_stop=4,sink_clock_pause=5,sink_clock_restart=6,sink_clock_rate=7,sink_set_clock=8,sink_process_sample=9,sink_shutdown=10,sink_process_sample_ex=11;
constexpr Guid iid_SampleGrabberCallback2=guid(0xca86aa50,0xc46e,0x429e,{0xab,0x27,0x90,0xd0,0x95,0xa7,0xa7,0xd5});
constexpr Guid MF_TOPONODE_SOURCE=guid(0x835c58ec,0xe075,0x4bc7,{0xbc,0xba,0x4d,0xe0,0x00,0xdf,0x9a,0xe6});
constexpr Guid MF_TOPONODE_PRESENTATION_DESCRIPTOR=guid(0x835c58ed,0xe075,0x4bc7,{0xbc,0xba,0x4d,0xe0,0x00,0xdf,0x9a,0xe6});
constexpr Guid MF_TOPONODE_STREAM_DESCRIPTOR=guid(0x835c58ee,0xe075,0x4bc7,{0xbc,0xba,0x4d,0xe0,0x00,0xdf,0x9a,0xe6});
constexpr Guid MF_TOPONODE_MEDIASTART=guid(0x835c58ea,0xe075,0x4bc7,{0xbc,0xba,0x4d,0xe0,0x00,0xdf,0x9a,0xe6});
constexpr Guid MF_TOPONODE_MEDIASTOP=guid(0x835c58eb,0xe075,0x4bc7,{0xbc,0xba,0x4d,0xe0,0x00,0xdf,0x9a,0xe6});
constexpr Guid MF_TOPONODE_STREAMID=guid(0x14932f9b,0x9087,0x4bb4,{0x84,0x12,0x51,0x67,0x14,0x5c,0xbe,0x04});
constexpr Guid MF_TOPONODE_NOSHUTDOWN_ON_REMOVE=guid(0x14932f9c,0x9087,0x4bb4,{0x84,0x12,0x51,0x67,0x14,0x5c,0xbe,0x04});
constexpr Guid MR_VIDEO_RENDER_SERVICE=guid(0x1092a86c,0xab1a,0x459a,{0xa3,0x36,0x83,0x1f,0xbc,0x4d,0x11,0xff});
constexpr Guid MR_VIDEO_MIXER_SERVICE=guid(0x073cd2fc,0x6cf4,0x40b7,{0x88,0x59,0xe8,0x95,0x52,0xc8,0x41,0xf8});
constexpr Guid iid_MediaSink=guid(0x6ef2a660,0x47c0,0x4666,{0xb1,0x3d,0xcb,0xb7,0x17,0xf2,0xfa,0x2c});
constexpr Guid MF_EVENT_TOPOLOGY_STATUS=guid(0x30c5018d,0x9a53,0x454b,{0xad,0x9e,0x6d,0x5f,0x8f,0xa7,0xc4,0x3b});
constexpr Guid MF_EVENT_SESSIONCAPS=guid(0x7e5ebcd0,0x11b8,0x4abe,{0xaf,0xad,0x10,0xf6,0x59,0x9a,0x7f,0x42});
constexpr Guid MF_EVENT_SESSIONCAPS_DELTA=guid(0x7e5ebcd1,0x11b8,0x4abe,{0xaf,0xad,0x10,0xf6,0x59,0x9a,0x7f,0x42});
constexpr Guid MF_EVENT_PRESENTATION_TIME_OFFSET=guid(0x5ad914d1,0x9b45,0x4a8d,{0xa2,0xc0,0x81,0xd1,0xe5,0x0b,0xfb,0x07});
constexpr Guid MF_SAMPLEGRABBERSINK_IGNORE_CLOCK=guid(0x0efda2c0,0x2b69,0x4e2e,{0xab,0x8d,0x46,0xdc,0xbf,0xf7,0xd2,0x5d});
constexpr Guid MF_SAMPLEGRABBERSINK_SAMPLE_TIME_OFFSET=guid(0x62e3d776,0x8100,0x4e03,{0xa6,0xe8,0xbd,0x38,0x57,0xac,0x9c,0x47});
constexpr Guid MF_RATE_CONTROL_SERVICE=guid(0x866fa297,0xb802,0x4bf8,{0x9d,0xc9,0x5e,0x3b,0x6a,0x9f,0x53,0xc9});
constexpr Guid MR_STREAM_VOLUME_SERVICE=guid(0xf8b5fa2f,0x32ef,0x46f5,{0xb1,0x72,0x13,0x21,0x21,0x2f,0xb2,0xc4});
constexpr Guid MR_POLICY_VOLUME_SERVICE=guid(0x1abaa2ac,0x9d3b,0x47c6,{0xab,0x48,0xc5,0x95,0x06,0xde,0x78,0x4d});
constexpr Guid MF_MT_ALL_SAMPLES_INDEPENDENT=guid(0xc9173739,0x5e56,0x461c,{0xb7,0x13,0x46,0xfb,0x99,0x5c,0xb9,0x5f});
constexpr Guid MF_MT_USER_DATA=guid(0xb6bc765f,0x4c3b,0x40a4,{0xbd,0x51,0x25,0x35,0xb6,0x6f,0xe0,0x9d});
constexpr Guid MF_MT_AAC_PAYLOAD_TYPE=guid(0xbfbabe79,0x7434,0x4d1c,{0x94,0xf0,0x72,0xa3,0xb9,0xe1,0x71,0x88});
constexpr Guid MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION=guid(0x7632f0e6,0x9538,0x4d61,{0xac,0xda,0xea,0x29,0xc8,0xc1,0x44,0x56});
constexpr Guid aac=guid(0x1610,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid hevc=guid(0x43564548,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid yv12=guid(0x32315659,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid iyuv=guid(0x56555949,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid i420=guid(0x30323449,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid yuy2=guid(0x32595559,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid uyvy=guid(0x59565955,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid rgb32=guid(22,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
constexpr Guid argb32=guid(21,0,0x10,{0x80,0,0,0xaa,0,0x38,0x9b,0x71});
inline bool attributes(Kind k){return k==Attributes || k==Sample || k==MediaType || k==Event || k==Stream || k==Presentation || k==Activate || k==Topology || k==TopologyNode || k==AsfProfile || k==AsfStreamConfig;}
inline std::span<const Method> methods(Kind k){switch(k){case AsfContentInfo:return methods_AsfContentInfo;case AsfProfile:return methods_AsfProfile;case AsfStreamConfig:return methods_AsfStreamConfig;case AsfMutex:return methods_AsfMutex;case AsfSplitter:return methods_AsfSplitter;case AsfSelector:return methods_AsfSelector;case AsfIndexer:return methods_AsfIndexer;case AsfMultiplexer:return methods_AsfMultiplexer;case SystemUnderlyingClock:return std::span{methods_TimeSource}.first(5);case ClockRateMatch:return methods_ClockRateMatch;case VideoOutputState:return {};case TranscodeProfile:return methods_TranscodeProfile;case DesiredSample:return methods_DesiredSample;case D3D12Sync:return methods_D3D12Sync;case D3D12SyncObject:return methods_D3D12SyncObject;case HostCallback:return methods_HostCallback;case TrackedSample:return methods_TrackedSample;case SampleAllocator:return methods_SampleAllocator;case AllocatorCallback:return methods_AllocatorCallback;case PluginControl:return methods_PluginControl;case TimeSource:return methods_TimeSource;case StateSink:return methods_StateSink;case LegacyBuffer:return methods_LegacyBuffer;case ComStream:return methods_ComStream;case Topology:return methods_Topology;case TopologyNode:return methods_TopologyNode;case Session:return methods_Session;case Clock:return methods_Clock;case RateControl:return methods_RateControl;case RateSupport:return methods_RateSupport;case Collection:return methods_Collection;case GetService:return methods_GetService;case SimpleVolume:return methods_SimpleVolume;case StreamVolume:return methods_StreamVolume;case Resolver:return methods_Resolver;case ByteStream:return methods_ByteStream;case Writer:return methods_Writer;case Reader:return methods_Reader;case MediaStream:return methods_MediaStream;case Source:return methods_Source;case Shutdown:return methods_Shutdown;case Generator:return methods_Generator;case Transform:return methods_Transform;case TwoD:return methods_TwoD;case TwoD2:return methods_TwoD2;case Attributes:return methods_Attributes;case Buffer:return methods_Buffer;case Sample:return methods_Sample;case MediaType:return methods_MediaType;case Async:return methods_Async;case Event:return methods_Event;case Queue:return methods_Queue;case Stream:return methods_Stream;case Presentation:return methods_Presentation;case TypeHandler:return methods_TypeHandler;case Manager:return methods_Manager;case Surface:return methods_Surface;case Activate:return methods_Activate;}return {};}
inline Guid iid(Kind k){switch(k){case AsfContentInfo:return iid_AsfContentInfo;case AsfProfile:return iid_AsfProfile;case AsfStreamConfig:return iid_AsfStreamConfig;case AsfMutex:return iid_AsfMutex;case AsfSplitter:return iid_AsfSplitter;case AsfSelector:return iid_AsfSelector;case AsfIndexer:return iid_AsfIndexer;case AsfMultiplexer:return iid_AsfMultiplexer;case SystemUnderlyingClock:return iid_Clock;case ClockRateMatch:return iid_ClockRateMatch;case VideoOutputState:return guid(0x8b47bee1,0x9bda,0x4c4e,{0x9a,0x66,0xc4,0x78,0x79,0xd9,0x9d,0x9f});case TranscodeProfile:return iid_TranscodeProfile;case DesiredSample:return iid_DesiredSample;case D3D12Sync:return iid_D3D12SyncCommands;case D3D12SyncObject:return iid_D3D12SyncObject;case HostCallback:return iid_HostCallback;case TrackedSample:return iid_TrackedSample;case SampleAllocator:return iid_SampleAllocatorEx;case AllocatorCallback:return iid_AllocatorCallback;case PluginControl:return iid_PluginControl2;case TimeSource:return iid_TimeSource;case StateSink:return iid_StateSink;case LegacyBuffer:return iid_LegacyBuffer;case ComStream:return iid_ComStream;case Topology:return iid_Topology;case TopologyNode:return iid_TopologyNode;case Session:return iid_Session;case Clock:return iid_PresentationClock;case RateControl:return iid_RateControl;case RateSupport:return iid_RateSupport;case Collection:return iid_Collection;case GetService:return iid_GetService;case SimpleVolume:return iid_SimpleVolume;case StreamVolume:return iid_StreamVolume;case Resolver:return iid_Resolver;case ByteStream:return iid_ByteStream;case Writer:return iid_Writer;case Reader:return iid_Reader;case MediaStream:return iid_MediaStream;case Source:return iid_Source;case Shutdown:return iid_Shutdown;case Generator:return iid_Generator;case Transform:return iid_Transform;case TwoD:return iid_TwoD;case TwoD2:return iid_TwoD2;case Attributes:return iid_Attributes;case Buffer:return iid_Buffer;case Sample:return iid_Sample;case MediaType:return iid_MediaType;case Async:return iid_Async;case Event:return iid_Event;case Queue:return iid_Queue;case Stream:return iid_Stream;case Presentation:return iid_Presentation;case TypeHandler:return iid_TypeHandler;case Manager:return iid_Manager;case Surface:return iid_Surface;case Activate:return iid_Activate;}return {};}
}
