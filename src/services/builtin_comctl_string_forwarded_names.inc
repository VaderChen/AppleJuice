// 通用控制項的兩版都以純序號公開這些字串函式，匯入與動態取址共用 KernelBase 的入口。
inline constexpr ForwardedExportName comctl_strings[]{
    {"#350",3,"StrChrA"},   {"#351",3,"StrRChrA"},  {"#352",3,"StrCmpNA"},  {"#353",3,"StrCmpNIA"},
    {"#354",3,"StrStrA"},   {"#355",3,"StrStrIA"},  {"#356",3,"StrCSpnA"},  {"#357",3,"StrToIntA"},
    {"#358",3,"StrChrW"},   {"#359",3,"StrRChrW"},  {"#360",3,"StrCmpNW"},  {"#361",3,"StrCmpNIW"},
    {"#362",3,"StrStrW"},   {"#363",3,"StrStrIW"},  {"#364",3,"StrCSpnW"},  {"#365",3,"StrToIntW"},
    {"#366",3,"StrChrIA"},  {"#367",3,"StrChrIW"},  {"#368",3,"StrRChrIA"}, {"#369",3,"StrRChrIW"},
    {"#372",3,"StrRStrIA"}, {"#373",3,"StrRStrIW"}, {"#374",3,"StrCSpnIA"}, {"#375",3,"StrCSpnIW"},
};
// DrawText 使用 User32 的排版，其他量測與繪製序號沿用同一個 GDI DC 與選取字型。
inline constexpr ForwardedExportName comctl_draw_text[]{
    {"#415",3,"DrawTextW"},{"#416",3,"DrawTextExW"},
};
inline constexpr ForwardedExportName comctl_gdi_text[]{
    {"#417",3,"ExtTextOutW"},{"#418",3,"GetCharWidthW"},{"#419",3,"GetTextExtentPointW"},
    {"#420",3,"GetTextExtentPoint32W"},{"#421",3,"TextOutW"},
};
inline constexpr ForwardedExports comctl_string_forwarders[]{
    {"comctl32.dll","kernelbase.dll",comctl_strings},
    {"comctl32.dll","user32.dll",comctl_draw_text},
    {"comctl32.dll","gdi32.dll",comctl_gdi_text},
    {"comctl32_v6.dll","kernelbase.dll",comctl_strings},
    {"comctl32_v6.dll","user32.dll",comctl_draw_text},
    {"comctl32_v6.dll","gdi32.dll",comctl_gdi_text},
};
