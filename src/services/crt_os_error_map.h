#pragma once
enum CrtOsErrorVersion { CrtLegacyOsError, CrtUniversalOsError };
static inline unsigned crt_map_os_error(unsigned error, enum CrtOsErrorVersion version){
    // 此處使用 Windows CRT 的 errno 數值；宿主平台的 errno 編號可能不同。
    switch(error){
    case 2: case 3: case 15: case 18: case 53: case 67: case 161: case 206: return 2;
    case 4: return 24;
    case 5: case 16: case 65: case 82: case 83: case 108: case 132: case 158: case 167: return 13;
    case 6: case 114: case 130: return 9;
    case 7: case 8: case 9: case 1816: return 12;
    case 10: return 7;
    case 11: return 8;
    case 17: return 18;
    case 80: case 183: return 17;
    case 89: case 164: case 215: return 11;
    case 109: return 32;
    case 112: return 28;
    case 128: case 129: return 10;
    case 145: return 41;
    case 1113: return version == CrtUniversalOsError ? 42 : 22;
    default:
        if(error>=19 && error<=36)return 13;
        if(error>=188 && error<=202)return 8;
        return 22;
    }
}
