#pragma once
#include <array>
#include "x64arm/windows_gui.hpp"
namespace x64arm {
// dpi：影像像素對應的解析度（頁面大小＝像素÷dpi 英吋）。
// page_points：各頁實體大小（點，寬、高）；給定時取代以 dpi 由像素反推的頁面大小（頁面點陣解析度可逐頁不同）。
std::vector<std::uint8_t> native_pdf_document(std::span<const GuiBitmap>,std::u16string_view title,unsigned copies=1,bool collate=false,double dpi=96,
                                              std::span<const std::array<double,2>> page_points={});
struct NativeSpoolDocument {std::vector<std::uint8_t> bytes;unsigned pages{};};
NativeSpoolDocument native_pdf_raw_document(std::span<const std::uint8_t>);
NativeSpoolDocument native_pdf_text_document(std::span<const std::u16string>,std::u16string_view title,unsigned width,unsigned height,unsigned copies=1,bool collate=false);
}
