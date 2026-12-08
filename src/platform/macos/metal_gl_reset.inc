// 先依 encoder 定位故障，避免將真正故障的批次當成受到系統復原波及。
static bool metal_gpu_innocent_victim(NSError* error){
    NSString* text=error.localizedDescription;
    if(!text || !([text containsString:@"InnocentVictim"] || [text containsString:@"victim of GPU error/recovery"]))return false;
    if(NSArray* encoders=error.userInfo[MTLCommandBufferEncoderInfoErrorKey])
        for(id<MTLCommandBufferEncoderInfo> info in encoders)
            if(info.errorState==MTLCommandEncoderErrorStateFaulted)return false;
    return true;
}

static OpenGlResetCause metal_gl_reset_cause(NSError* error){
    if(metal_gpu_innocent_victim(error))return OpenGlResetCause::Innocent;
    if(![error.domain isEqualToString:MTLCommandBufferErrorDomain])return OpenGlResetCause::None;
    switch(error.code){
    case MTLCommandBufferErrorTimeout:
    case MTLCommandBufferErrorPageFault:
    case MTLCommandBufferErrorStackOverflow:
        return OpenGlResetCause::Guilty;
    case MTLCommandBufferErrorInternal:
    case MTLCommandBufferErrorAccessRevoked:
    case 11: // MTLCommandBufferErrorDeviceRemoved，Apple Silicon SDK 已標為棄用。
        return OpenGlResetCause::Unknown;
    default:
        return OpenGlResetCause::None;
    }
}
