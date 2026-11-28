#pragma once
/* 舊版寬字串與 MSVCRT 格式，加上該 CRT 選定的指數位數。 */
static inline unsigned x64arm_crt_output_options(unsigned flag) {
    return 4U|8U|(flag?0U:16U);
}
