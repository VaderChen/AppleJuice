/* WDK 巨集對 ASCII 以字元值查表，最高位設為一的位元組另依 OEM 碼頁判讀。
 * 旗標依序代表 FAT、HPFS、NTFS、萬用字元、OLE。匯出的資料格保存唯讀表的指標。 */
enum { FS_FAT = 1, FS_HPFS = 2, FS_WILD = 8 };
static const uint8_t fs_ansi_flags[128] = {
    0x00,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,
    0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,
    0x17,0x07,0x18,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x18,0x16,0x16,0x17,0x07,0x00,
    0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x04,0x16,0x18,0x16,0x18,0x18,
    0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,
    0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x16,0x00,0x16,0x17,0x17,
    0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,
    0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x17,0x10,0x17,0x17,0x17,
};
const uint8_t *const FsRtlLegalAnsiCharacterArray __asm__(LABEL(FsRtlLegalAnsiCharacterArray)) = fs_ansi_flags;

static int fs_component_legal(const uint8_t *name, unsigned length, int fat, int wild,
                              const uint16_t *lead)
{
    if (!length || (!fat && length > 255)) return 0;
    if (wild && name[0] == '.' && (length == 1 || (length == 2 && name[1] == '.'))) return 1;
    unsigned dot = length, dots = 0;
    int has_wild = 0, space_before_dot = 0, previous = 0;
    for (unsigned i = 0; i < length; ++i) {
        unsigned c = name[i];
        if (lead && lead[c]) {
            if (++i == length) return 0;
            previous = -1;
            continue;
        }
        if (c < 128) {
            unsigned flags = fs_ansi_flags[c];
            if (!(flags & (fat ? FS_FAT : FS_HPFS)) && !(wild && (flags & FS_WILD))) return 0;
            if (flags & FS_WILD) has_wild = 1;
        }
        if (c == '.') {
            dot = i;
            ++dots;
            if (previous == ' ') space_before_dot = 1;
        }
        previous = (int)c;
    }
    if (fat && has_wild) return 1;
    if (previous == '.' || previous == ' ') return 0;
    if (!fat) return 1;
    return dot > 0 && dot <= 8 && dots <= 1 && !space_before_dot &&
           (!dots || length-dot-1 <= 3);
}

static uint8_t fs_dbcs_legal(FsString name, uint8_t wild, uint8_t path, uint8_t leading, int fat)
{
    if (!name.length || name.length > name.maximum || !name.buffer) return 0;
    unsigned at = 0;
    if (name.buffer[0] == '\\') {
        if (!leading) return 0;
        if (++at == name.length) return 1;
    }
    const uint16_t *lead = NlsOemLeadByteInfo;
    unsigned start = at;
    while (at < name.length) {
        unsigned c = name.buffer[at++];
        if (lead && lead[c]) {
            if (at == name.length) return 0;
            ++at;
        } else if (c == '\\') {
            if (!path || !fs_component_legal(name.buffer+start,at-start-1,fat,wild,lead)) return 0;
            start = at;
        }
    }
    return start == at || fs_component_legal(name.buffer+start,at-start,fat,wild,lead);
}

API(uint8_t,NTAPI,FsRtlIsFatDbcsLegal,(FsString name, uint8_t wild, uint8_t path, uint8_t leading))
{
    return fs_dbcs_legal(name,wild,path,leading,1);
}

API(uint8_t,NTAPI,FsRtlIsHpfsDbcsLegal,(FsString name, uint8_t wild, uint8_t path, uint8_t leading))
{
    return fs_dbcs_legal(name,wild,path,leading,0);
}
