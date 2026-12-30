#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/windows_dib_rows.hpp"
#include "x64arm/windows_transform.hpp"
#include "x64arm/windows_gdi_path.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/windows_userdraw.hpp"
#include "x64arm/windows_palette.hpp"
#include "x64arm/windows_fonts.hpp"
#include "gdi_batch_layout.h"
#include "gdi_ddb.hpp"
#include "gdi_driver_surfaces.hpp"
#include "kmt_primary_surface.hpp"
#include "windows_icm_store.hpp"
#include "windows_locale_data.hpp"
#include <unicode/utf8.h>
#include <unicode/uchar.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <cstdio>
namespace x64arm {
namespace {
bool known_gdi_brush(const GuiState& gui,std::uint64_t handle){
    return (handle>=0xb000 && handle<=0xb005) || handle==0xb012 || gui.brushes.contains(handle);
}
// 驅動程式以墨量為索引。一般模式保留 3:3:2 的位元位置，反向模式則緊密排列於中央。
std::uint32_t cmy_palette_entry(unsigned mask, bool inverted, unsigned index) {
    if (!mask) return (inverted ? index : 255 - index) * 0x010101U;
    const unsigned cyan = mask <= 2 ? 3 + mask : mask >> 5;
    const unsigned magenta = mask <= 2 ? 3 + mask : (mask >> 2) & 7;
    const unsigned yellow = mask <= 2 ? 3 + mask : mask & 3;
    const unsigned count = (cyan + 1) * (magenta + 1) * (yellow + 1);
    unsigned c, m, y;
    if (!inverted && mask > 2) {
        c = std::min(index >> 5, cyan);
        m = std::min((index >> 2) & 7, magenta);
        y = std::min(index & 3, yellow);
    } else {
        if (inverted) {
            // 以白色端為起點計算墨量。奇數色立方在中央多佔一格以支援 XOR。
            const int from_white = 255 - static_cast<int>(index);
            const int padding = (256 - count) / 2;
            const int rank = from_white - padding - ((count & 1) && index < 128);
            index = static_cast<unsigned>(std::clamp(rank, 0, static_cast<int>(count - 1)));
        } else {
            index = std::min(index, count - 1);
        }
        y = index % (yellow + 1);
        index /= yellow + 1;
        m = index % (magenta + 1);
        c = index / (magenta + 1);
    }
    const auto intensity = [](unsigned ink, unsigned maximum) {
        return ((maximum - ink) * 255 + maximum / 2) / maximum;
    };
    return intensity(c, cyan) | (intensity(m, magenta) << 8) | (intensity(y, yellow) << 16);
}

std::uint32_t gamma_channel(unsigned value, std::uint16_t gamma) {
    if (!value || value == 255 || gamma == 10000) return value;
    if (!gamma) return 0;
    return static_cast<std::uint32_t>(std::lround(255 * std::pow(value / 255.0, 10000.0 / gamma)));
}
bool trace_gdi_calls(){static const bool enabled=std::getenv("X64ARM_TRACE_GDI_CALLS")!=nullptr;return enabled;}
double trace_gdi_time(){return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();}
// DDB 的單色位元在 ROP 前轉換。以透明色鍵保留符合的像素，其餘像素由 PATCOPY 上色。
std::shared_ptr<RasterSurface> map_blit_colors(RasterSurface& source,std::uint32_t key,std::uint32_t match,std::uint32_t other){
    auto mapped=make_hardware_raster(source.width(),source.height());
    if(!mapped)throw std::bad_alloc{};
    const GuiRect bounds{0,0,static_cast<std::int32_t>(source.width()),static_cast<std::int32_t>(source.height())};
    GuiDraw fill;fill.kind=GuiDraw::Kind::Fill;fill.right=bounds[2];fill.bottom=bounds[3];fill.color=match;
    mapped->draw(fill);
    RasterBlit paint;paint.operation=0xf0;paint.transparent=key;paint.brush.color=other;
    mapped->blit(source,bounds,bounds,GuiDc{},UINT32_MAX,paint);
    return mapped;
}
std::optional<GuiRect> blit_rect(std::int32_t x,std::int32_t y,std::int32_t width,std::int32_t height){
    const auto right=static_cast<std::int64_t>(x)+width,bottom=static_cast<std::int64_t>(y)+height;
    if(right<INT32_MIN || right>INT32_MAX || bottom<INT32_MIN || bottom>INT32_MAX)return std::nullopt;
    return GuiRect{x,y,static_cast<std::int32_t>(right),static_cast<std::int32_t>(bottom)};
}
void logical_clip(GuiDraw& draw,const GuiDc& dc,const GuiRect& rect){
    auto region=gui_transform_region_rect(gui_device_transform(dc),rect);
    if(dc.clipped)region=gui_region_combine(region,GuiRegion{dc.clip},1);
    if(!dc.excluded.empty())region=gui_region_combine(region,dc.excluded,4);
    draw.clipped=true;draw.clip=gui_region_bounds(region);draw.excluded=gui_region_combine(GuiRegion{draw.clip},region,4);
}
}
std::uint64_t WindowsServices::gdi_batch_cell() const {
    if(!runtime_.image.base)return 0;
    const auto thread=threads_.items.find(threads_.current);
    const auto teb=thread==threads_.items.end()?teb_base_.value:thread->second.teb;
    return teb?teb+(x86_?X64ARM_GDI_BATCH_X86_OFFSET:X64ARM_GDI_BATCH_X64_OFFSET):0;
}
void WindowsServices::mark_gdi_surface(GuestMemory& memory,std::uint64_t key){
    auto& batch=gdi_batches_[threads_.current];const bool empty=batch.surfaces.empty();batch.surfaces.insert(key);
    if(empty)if(const auto cell=gdi_batch_cell())memory.store(GuestAddress{cell+X64ARM_GDI_BATCH_PENDING_OFFSET},32,1);
}
std::uint32_t WindowsServices::gdi_batch_limit(GuestMemory& memory,std::optional<std::uint32_t> value){
    const auto cell=gdi_batch_cell();auto& batch=gdi_batches_[threads_.current];
    const auto stored=cell?static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32)):batch.limit;
    const auto previous=stored?stored:X64ARM_GDI_BATCH_DEFAULT;
    if(value){batch.limit=*value?*value:X64ARM_GDI_BATCH_DEFAULT;if(cell)memory.store(GuestAddress{cell},32,batch.limit);}
    return previous;
}
bool WindowsServices::flush_gdi_batch(GuestMemory& memory){
    const auto found=gdi_batches_.find(threads_.current);if(found==gdi_batches_.end() || found->second.surfaces.empty())return true;
    auto pending=std::move(found->second.surfaces);found->second.surfaces.clear();found->second.calls=0;bool success=true;
    // 僅完成呼叫執行緒碰過的表面；不遍歷或發布其他執行緒的 DIB。
    // 繪製及讀回沿用既有 Metal／DIB codec，包含掃描列方向、色表與 padding。
    for(const auto key:pending)if(const auto surface=rasters_.find(key);surface!=rasters_.end()){
        try{surface->second->synchronize_batch();if(gui_.bitmaps.contains(key))sync_raster_bitmap(memory,key);}
        catch(const std::bad_alloc&){last_error_=8;success=false;}
        catch(const std::runtime_error&){last_error_=31;success=false;}
    }
    if(const auto cell=gdi_batch_cell())memory.store(GuestAddress{cell+X64ARM_GDI_BATCH_PENDING_OFFSET},32,0);
    return success;
}
bool WindowsServices::begin_gdi_batch_call(GuestMemory& memory,const WindowsServiceDescriptor& service){
    // 只有 BOOL 繪圖可延後；其他 GDI 操作在進入 provider 前完成既有批次。
    // 此邊界共用於文字、路徑、圖像及繪圖狀態，物件切換後可直接讀 DIB。
    static constexpr std::string_view names[]{"BitBlt","StretchBlt","PatBlt","PolyPatBlt","AlphaBlend","GdiAlphaBlend",
        "TransparentBlt","GradientFill","GdiGradientFill","TextOutA","TextOutW","ExtTextOutA","ExtTextOutW",
        "LineTo","Polyline","PolylineTo","Polygon","PolyPolygon","PolyPolyline","PolyBezier","PolyBezierTo",
        "Rectangle","Ellipse","RoundRect","Arc","ArcTo","Chord","Pie","AngleArc","FillPath","StrokePath","StrokeAndFillPath","SetPixelV"};
    const bool batchable=(service.family=="gdi32.dll" || service.family=="msimg32.dll") && std::find(std::begin(names),std::end(names),service.symbol)!=std::end(names);
    if(!batchable)(void)flush_gdi_batch(memory);
    return batchable;
}
bool WindowsServices::end_gdi_batch_call(GuestMemory& memory,bool batchable){
    const auto found=gdi_batches_.find(threads_.current);if(found==gdi_batches_.end() || found->second.surfaces.empty())return true;
    if(!batchable || ++found->second.calls>=gdi_batch_limit(memory))return flush_gdi_batch(memory);
    return true;
}
GuiFont gui_font(const GuiState& gui, std::uint64_t handle) {
    GuiFont font;
    const auto found = gui.fonts.find(handle);
    if (found == gui.fonts.end()) {
        if (handle == 0xb00a || handle == 0xb00b || handle == 0xb010) font.pitch_family = 1;
        return font;
    }
    const auto& bytes = found->second;
    if (bytes.size() != 60 && bytes.size() != 92) return font;
    const auto integer = [&](unsigned offset) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t{bytes[offset + i]} << (8 * i);
        return std::bit_cast<std::int32_t>(value);
    };
    font.height = integer(0); font.width = integer(4); font.weight = integer(16);
    font.italic = bytes[20] != 0; font.underline = bytes[21] != 0; font.strikeout = bytes[22] != 0;
    font.charset = bytes[23]; font.pitch_family = bytes[27];
    if (bytes.size() == 92) {
        for (unsigned i = 28; i < 92; i += 2) {
            const auto value = static_cast<char16_t>(bytes[i] | (std::uint16_t{bytes[i + 1]} << 8));
            if (!value) break;
            font.face.push_back(value);
        }
    } else {
        std::string face;
        for (unsigned i = 28; i < 60 && bytes[i]; ++i) face.push_back(static_cast<char>(bytes[i]));
        // LOGFONTA 的字型名稱依程序 ACP 解碼，與其餘 A 版字串 API 相同。
        font.face = ansi_to_utf16_lossy(face);
    }
    if(const auto native=gui.font_natives.find(handle);native!=gui.font_natives.end())font.native=native->second;
    else{
        const auto same=[](std::u16string_view a,std::u16string_view b){return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char16_t x,char16_t y){if(x>=u'A' && x<=u'Z')x=static_cast<char16_t>(x+32);if(y>=u'A' && y<=u'Z')y=static_cast<char16_t>(y+32);return x==y;});};
        std::int64_t best=INT64_MAX;
        for(auto resource=gui.memory_fonts.rbegin();resource!=gui.memory_fonts.rend();++resource)for(const auto& face:resource->second){
            if(!same(font.face,face.family) && !same(font.face,face.full_name) && !same(font.face,face.postscript_name))continue;
            const auto distance=std::abs(static_cast<std::int64_t>(font.weight)-face.weight)+(font.italic==face.italic?0:1000);if(distance<best){best=distance;font.native=face.native;}
        }
    }
    return font;
}
GuiFontMetrics fallback_font_metrics(const GuiFont& font) {
    // Headless 後端使用一致的比例模型；原生後端回報實際選用字型的量測結果。
    const auto requested = std::clamp<std::int64_t>(font.height ? std::abs(static_cast<std::int64_t>(font.height)) : 13, 1, 512);
    GuiFontMetrics metrics;
    metrics.height = static_cast<std::int32_t>(font.height > 0 ? requested : (requested * 16 + 12) / 13);
    metrics.ascent = std::max(1, metrics.height * 13 / 16); metrics.descent = metrics.height - metrics.ascent;
    metrics.average_width = font.width ? static_cast<std::int32_t>(std::clamp<std::int64_t>(std::abs(static_cast<std::int64_t>(font.width)), 1, 512))
        : std::max(1, metrics.height * 7 / 16);
    metrics.fixed_pitch = (font.pitch_family & 3) == 1 || (font.pitch_family & 0xf0) == 0x30;
    metrics.maximum_width = metrics.fixed_pitch ? metrics.average_width : metrics.average_width + 1;
    return metrics;
}
std::uint64_t WindowsServices::create_dib_bitmap(GuestMemory& memory,const GuestState& state,std::uint32_t width,std::int32_t height,std::uint16_t bpp,std::uint64_t section,std::uint32_t offset){
    const auto stride=((width*bpp+31)/32)*4;
    return create_dib_bitmap_with_storage(memory,state,width,height,bpp,stride,section,offset,0);
}
std::uint64_t WindowsServices::create_dib_bitmap_with_storage(GuestMemory& memory,const GuestState& state,
        std::uint32_t width,std::int32_t height,std::uint16_t bpp,std::uint32_t stride,std::uint64_t section,std::uint32_t offset,std::uint64_t external_bits){
    const auto rows=static_cast<std::uint32_t>(height<0?-height:height);
    std::uint64_t view=0;const auto size=static_cast<std::uint64_t>(stride)*rows;
    const auto address=external_bits?external_bits:section?map_dib_section(memory,section,offset,size,view):allocate_heap(memory,size);
    if(!address){if(!section)last_error_=8;return 0;}
    try {
        GuiBitmap bitmap{width,rows,std::vector<std::uint32_t>(static_cast<std::size_t>(width)*rows,bpp==24?0xff000000U:0U)};
        if(bpp==16)bitmap.dib_masks={0x7c00,0x3e0,0x1f,0};else if(bpp==24)bitmap.dib_masks[3]=0;
        bitmap.dib_view=view;bitmap.dib_section=section;bitmap.dib_offset=section?offset:0;
        bitmap.stride=stride;bitmap.bits_per_pixel=bpp;bitmap.signed_height=height;bitmap.dib_address=address;bitmap.dib_external=external_bits!=0;
        bitmap.dib_palette=gui_dib_palette(bpp);
        const auto handle=gui_.next_object;gui_.bitmaps.emplace(handle,std::move(bitmap));++gui_.next_object;return handle;
    }catch(...){if(view)(void)unmap_file_view(memory,view,true);else if(!external_bits)(void)free_heap(memory,address,state);throw;}
}
bool WindowsServices::import_dib_bitmap(GuestMemory& memory,std::uint64_t handle){
    const auto found=gui_.bitmaps.find(handle);if(found==gui_.bitmaps.end() || !found->second.dib_address)return false;
    auto& bitmap=found->second;dib_scratch_.resize(static_cast<std::size_t>(bitmap.stride)*bitmap.height);
    memory.read(GuestAddress{bitmap.dib_address},dib_scratch_);bool changed=false;
    const DibRowCodec codec(bitmap.bits_per_pixel,bitmap.dib_masks,bitmap.dib_palette);
    for(std::uint32_t y=0;y<bitmap.height;++y){const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
        if(!codec.decode(std::span(dib_scratch_).subspan(static_cast<std::size_t>(row)*bitmap.stride,bitmap.stride),std::span(bitmap.pixels).subspan(static_cast<std::size_t>(y)*bitmap.width,bitmap.width),&changed))throw HostCallFault("DIB 掃描列長度不符");
    }
    bitmap.dib_upload_pending|=changed;return changed;
}
void WindowsServices::export_dib_bitmap(GuestMemory& memory,std::uint64_t handle){
    auto& bitmap=gui_.bitmaps.at(handle);if(!bitmap.dib_address)return;
    // padding 不是像素，不應因 GDI 畫圖而破壞程式放在其中的值。
    dib_scratch_.resize(static_cast<std::size_t>(bitmap.stride)*bitmap.height);memory.read(GuestAddress{bitmap.dib_address},dib_scratch_);
    const DibRowCodec codec(bitmap.bits_per_pixel,bitmap.dib_masks,bitmap.dib_palette);
    for(std::uint32_t y=0;y<bitmap.height;++y){const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
        if(!codec.encode(std::span(bitmap.pixels).subspan(static_cast<std::size_t>(y)*bitmap.width,bitmap.width),std::span(dib_scratch_).subspan(static_cast<std::size_t>(row)*bitmap.stride,bitmap.stride),true))throw HostCallFault("DIB 掃描列長度不符");
    }
    memory.write(GuestAddress{bitmap.dib_address},dib_scratch_);bitmap.dib_upload_pending=false;
    if(bitmap.bits_per_pixel<=8)for(std::uint32_t y=0;y<bitmap.height;++y){const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
        if(!codec.decode(std::span(dib_scratch_).subspan(static_cast<std::size_t>(row)*bitmap.stride,bitmap.stride),std::span(bitmap.pixels).subspan(static_cast<std::size_t>(y)*bitmap.width,bitmap.width),&bitmap.dib_upload_pending))throw HostCallFault("DIB 色表索引不合法");}
}
std::shared_ptr<RasterSurface> WindowsServices::raster_surface(GuestMemory& memory,std::uint64_t hdc,bool writing){
    const auto dc=gui_.contexts.find(hdc);if(dc==gui_.contexts.end())return {};
    if(!writing && hdc>0x10000000 && !gui_.windows.contains(hdc-0x10000000) && gui_.dc_objects.contains(hdc))
        return remote_raster_snapshot(memory,hdc);
    if(writing && !printer_drawing_enabled(hdc) && !prepare_legacy_printer_page(memory,hdc))return {};
    auto surface=raster_for_target(memory,hdc,dc->second.bitmap,writing);
    if(writing && dc->second.icm_mode==2 && icm_profiles_)
        return icm_drawing_surface(std::move(surface),icm_profiles_->drawing_mapping(hdc));
    return surface;
}
std::shared_ptr<KmtPrimarySurface> WindowsServices::kmt_desktop_primary(const std::array<std::uint32_t,4>* set_mode,bool inspect){
    if(!has_kmt_primary_raster || !runtime_.network.external_io)return {};
    if(!set_mode && !inspect)refresh_gui_areas();
    auto& binding=kmt_primary_binding(processes_);
    KmtPrimaryMode initial{};
    if(set_mode)initial={(*set_mode)[0],(*set_mode)[1],(*set_mode)[2],(*set_mode)[3]};
    else if(!inspect && !binding.current){
        const auto area=native_gui_?native_gui_->screen_area():GuiRect{0,0,1440,900};
        const auto native=native_gui_?native_gui_->current_display_mode():std::optional<GuiDisplayMode>{};
        initial={static_cast<std::uint32_t>(area[2]-area[0]),static_cast<std::uint32_t>(area[3]-area[1]),32,
            native && native->refresh_denominator?(native->refresh_numerator+native->refresh_denominator/2)/native->refresh_denominator:60U};
    }else if(binding.current)initial=binding.current->mode;
    const auto action=set_mode?(inspect?KmtPrimaryAction::follow_host:KmtPrimaryAction::set_mode):
        (inspect?KmtPrimaryAction::inspect:KmtPrimaryAction::ensure);
    auto surface=open_kmt_primary_surface(mapping_session(),action,initial,0,binding.current);
    if(surface && surface!=binding.current && action!=KmtPrimaryAction::set_mode && surface->explicit_mode){
        const auto& m=surface->mode;
        gui_.display_mode=std::array{m.width,m.height,m.bits_per_pixel,m.refresh};
        gui_area_cached_={};
    }
    binding.current=surface;
    return surface;
}
std::shared_ptr<RasterSurface> WindowsServices::raster_for_target(GuestMemory& memory,std::uint64_t hdc,std::uint64_t bitmap_handle,bool writing){
    const auto context=gui_.contexts.find(hdc);
    if(context!=gui_.contexts.end() && context->second.information)return {};
    constexpr std::uint64_t screen_dc=0x10000000U;
    if(!bitmap_handle && context!=gui_.contexts.end() && (hdc==screen_dc || context->second.display)){
        // CreateDC(DISPLAY) 與 GetDC(NULL) 指向同一個沙箱主顯示表面。
        const auto area=gui_screen_area();
        const auto width=static_cast<std::uint32_t>(area[2]-area[0]),height=static_cast<std::uint32_t>(area[3]-area[1]);
        if(!width || !height)return {};
        auto& display=rasters_[screen_dc];
        auto& binding=kmt_primary_binding(processes_);
        const auto primary=binding.current?binding.current:kmt_desktop_primary();
        if(primary && primary->pixels){
            if(display!=binding.raster.lock() || binding.raster_share!=primary->share || !display){
                if(display)display->flush(true);
                display=make_kmt_primary_raster(primary);
                binding.raster=display;
                binding.raster_share=primary->share;
            }
        }else if(binding.raster_share || !display || display->width()!=width || display->height()!=height){
            if(display)display->flush(true);
            display=make_hardware_raster(width,height);
            binding.raster.reset();
            binding.raster_share=0;
        }
        if(writing)mark_gdi_surface(memory,screen_dc);
        return display;
    }
    import_dib_bitmap(memory,bitmap_handle);
    const auto window=hdc>=0x10000000?gui_.windows.find(hdc-0x10000000):gui_.windows.end();
    // 離屏點陣圖不依賴視窗系統，使用相同的 DIB 上傳、繪製及批次發布流程。
    if(!native_gui_ && window==gui_.windows.end() && !gui_.bitmaps.contains(bitmap_handle)){
        const auto key=bitmap_handle?bitmap_handle:hdc;
        const auto found=rasters_.find(key);
        if(found!=rasters_.end() && writing)mark_gdi_surface(memory,key);
        return found==rasters_.end()?std::shared_ptr<RasterSurface>{}:found->second;
    }
    std::uint64_t key=hdc,resource=0;std::uint32_t width=0,height=0;std::span<const std::uint32_t> pixels;void* view=nullptr;
    if(window!=gui_.windows.end()){width=window->second.width;height=window->second.height;
        if(native_gui_)view=native_gui_->graphics_view(window->first);
        else if(window->second.layered_stride==width && window->second.layered_pixels.size()==std::uint64_t{width}*height)pixels=window->second.layered_pixels;}
    else {const auto bitmap=gui_.bitmaps.find(bitmap_handle);if(bitmap==gui_.bitmaps.end())return {};key=bitmap_handle;width=bitmap->second.width;height=bitmap->second.height;pixels=bitmap->second.pixels;resource=bitmap->second.resource_id;}
    if(!width || !height)return {};
    const auto found=rasters_.find(key);
    auto surface=found==rasters_.end()?std::shared_ptr<RasterSurface>{}:found->second;
    bool shared=raster_shared_.contains(key);
    if(!surface && resource){
        auto cached=raster_templates_.find(resource);
        if(cached==raster_templates_.end()){
            std::uint64_t bytes=0;for(const auto& [id,item]:raster_templates_){(void)id;bytes+=std::uint64_t{item->width()}*item->height()*4;}
            if(raster_templates_.size()>=32 || bytes+std::uint64_t{width}*height*4>gpu_memory_stats().limit/4)raster_templates_.clear();
            auto resource_surface=make_hardware_raster(width,height,pixels);
            if(!resource_surface)return {};
            cached=raster_templates_.emplace(resource,std::move(resource_surface)).first;
        }
        surface=cached->second;shared=true;
    }
    const bool created=!surface || surface->width()!=width || surface->height()!=height;
    if(created){surface=make_hardware_raster(width,height,pixels,view);if(!surface)return {};if(window!=gui_.windows.end()){
            if(native_gui_)native_gui_->graphics_surface(window->first,surface);
            else if(pixels.empty())for(const auto& draw:window->second.drawing)surface->draw(draw);
            // 子視窗的畫布在自己繪製前顯示父視窗已畫好的像素（Windows 的子視窗與父視窗共用同一塊畫面，建立子視窗不會清掉底下的內容）。
            // 只畫部分區域、其餘沿用底圖的程式（三國志 VIII 的武將選擇對話框只畫上方面板）原本會露出全白。
            // X64ARM_CHILD_RASTER_INHERIT=0 恢復全白起始作對照。
            static const bool inherit_parent=[] {const auto* value=std::getenv("X64ARM_CHILD_RASTER_INHERIT");return !value || std::string_view(value)!="0";}();
            if(inherit_parent && native_gui_ && pixels.empty() && window->second.parent && gui_.windows.contains(window->second.parent)){
                const auto parent=rasters_.find(0x10000000U+window->second.parent);
                if(parent!=rasters_.end() && parent->second && parent->second!=surface){
                    const auto x=window->second.x,y=window->second.y;
                    const auto left=std::max(0,x),top=std::max(0,y);
                    const auto right=std::min<std::int64_t>(std::int64_t{x}+width,parent->second->width()),bottom=std::min<std::int64_t>(std::int64_t{y}+height,parent->second->height());
                    if(right>left && bottom>top){
                        GuiDc copy_dc;const std::array<std::int32_t,4> source{left,top,static_cast<std::int32_t>(right),static_cast<std::int32_t>(bottom)};
                        const std::array<std::int32_t,4> destination{left-x,top-y,static_cast<std::int32_t>(right-x),static_cast<std::int32_t>(bottom-y)};
                        surface->blit(*parent->second,destination,source,copy_dc,UINT32_MAX);
                    }
                }
            }
        }}
    if(writing && window!=gui_.windows.end()){
        if(!window->second.erasing)window->second.background_raster=false;
        else if(created)window->second.background_raster=true;
    }
    if(writing && shared){
        auto independent=make_hardware_raster(width,height);GuiDc copy_dc;const std::array<std::int32_t,4> rect{0,0,static_cast<std::int32_t>(width),static_cast<std::int32_t>(height)};independent->blit(*surface,rect,rect,copy_dc,UINT32_MAX);surface=std::move(independent);shared=false;
    }
    if(window==gui_.windows.end()){auto& bitmap=gui_.bitmaps.at(key);if((bitmap.dib_address && (created || bitmap.dib_upload_pending)) || (bitmap.raw_alpha && created)){surface->set_dib_alpha(bitmap.dib_address && bitmap.bits_per_pixel==32);surface->upload(bitmap.pixels,true);bitmap.dib_upload_pending=false;}}
    if(shared)raster_shared_.insert(key);else raster_shared_.erase(key);
    rasters_[key]=surface;if(writing)mark_gdi_surface(memory,key);return surface;
}
void WindowsServices::sync_raster_bitmap(GuestMemory& memory,std::uint64_t handle){
    import_dib_bitmap(memory,handle);
    const auto surface=rasters_.find(handle),unused=rasters_.end();
    if(surface!=unused && !raster_shared_.contains(handle) && gui_.bitmaps.contains(handle)){
        auto& bitmap=gui_.bitmaps.at(handle);if(bitmap.dib_address && bitmap.dib_upload_pending){surface->second->upload(bitmap.pixels,true);bitmap.dib_upload_pending=false;}
        bitmap.pixels=surface->second->snapshot().pixels;bitmap.resource_id=0;export_dib_bitmap(memory,handle);
    }
}
std::uint64_t WindowsServices::create_pattern_brush(GuestState& state,GuestMemory& memory,GuiBitmap pattern,
        std::span<const std::uint8_t> bits,std::uint64_t source,std::optional<std::uint32_t> dib_usage){
    const auto handle=gui_.next_object;
    // 筆刷獨立擁有原始列，保留重複色盤索引、未使用的位元及列填充。
    const auto backing=bits.empty()?0:allocate_heap(memory,bits.size());
    if(!bits.empty() && !backing)throw std::bad_alloc();
    try{
        if(backing)memory.write(GuestAddress{backing},bits);
        pattern.dib_address=backing;
        gui_.brush_patterns.emplace(handle,std::move(pattern));
        gui_.brush_pattern_descriptions.emplace(handle,std::array<std::uint64_t,2>{dib_usage.value_or(GuiState::bitmap_pattern_usage),source});
        gui_.brushes.emplace(handle,0);
    }catch(...){
        gui_.brush_patterns.erase(handle);gui_.brush_pattern_descriptions.erase(handle);
        if(backing)(void)free_heap(memory,backing,state);
        throw;
    }
    ++gui_.next_object;
    return handle;
}

std::shared_ptr<RasterSurface> WindowsServices::gdi_translated_brush(std::uint64_t brush,std::uint64_t hdc) const{
    if(!icm_profiles_)return {};
    const auto entry=icm_profiles_->brush_translations.find({brush,hdc});
    if(entry==icm_profiles_->brush_translations.end())return {};
    const auto context=gui_.contexts.find(hdc);
    if(context==gui_.contexts.end() || context->second.color_space!=entry->second.color_space ||
       context->second.icm_profile!=entry->second.profile)return {};
    return entry->second.surface;
}
std::shared_ptr<RasterSurface> WindowsServices::gdi_brush_raster(GuestMemory& memory,std::uint64_t handle,std::uint64_t hdc,GuiDraw& draw){
    const auto* bitmap=gui_.brush_pattern(handle);
    if(!bitmap)return {};
    const auto& dc=gui_.contexts.at(hdc);
    const auto mapping=dc.icm_mode==2 && icm_profiles_?icm_profiles_->drawing_mapping(hdc):nullptr;
    if(dc.icm_mode==2 && icm_profiles_){
        const auto state=icm_profiles_->dc_colors.find(hdc);
        const bool proof=state!=icm_profiles_->dc_colors.end() && state->second.proof_enabled;
        if(auto translated=proof?nullptr:gdi_translated_brush(handle,hdc)){
            draw.pattern_brush=handle;draw.pattern_monochrome=false;return translated;
        }
    }
    const auto& pattern=*bitmap;
    const auto usage=gui_.brush_pattern_usage(handle);
    const auto published=gui_.brush_bitmap_handles.find(handle);
    draw.pattern_brush=handle;
    draw.pattern_monochrome=pattern.bits_per_pixel==1 && usage==GuiState::bitmap_pattern_usage;
    const bool indexed=usage!=GuiState::bitmap_pattern_usage && usage && pattern.bits_per_pixel<=8;
    if(indexed || (mapping && !draw.pattern_monochrome)){
        // 先解析目的 DC 的邏輯色盤，再轉換原始筆刷。NT 已轉成裝置色的圖樣直接沿用。
        if(published!=gui_.brush_bitmap_handles.end())import_dib_bitmap(memory,published->second);
        auto colors=pattern.pixels;
        if(indexed)for(auto& color:colors)color=gui_resolve_color(gui_,dc,0x01000000U|(color&0xffffU));
        if(mapping && !draw.pattern_monochrome && !mapping->convert(colors))throw HostCallFault("圖樣色彩轉換失敗");
        return make_hardware_raster(pattern.width,pattern.height,colors);
    }
    if(published!=gui_.brush_bitmap_handles.end())return raster_for_target(memory,0,published->second,false);
    const auto cached=rasters_.find(handle);
    if(cached!=rasters_.end())return cached->second;
    auto surface=make_hardware_raster(pattern.width,pattern.height,pattern.pixels);
    rasters_.emplace(handle,surface);
    return surface;
}
std::shared_ptr<RasterSurface> WindowsServices::gdi_blit_pattern(GuestMemory& memory,std::uint64_t hdc,const GuiDc& dc,
                                                                 std::uint64_t handle,GuiDraw& brush){
    const auto solid=gui_.brushes.find(handle);
    brush.color=handle==0xb012?dc.dc_brush_color:solid!=gui_.brushes.end()?solid->second:
        handle==0xb000?0xffffff:handle==0xb001?0xc0c0c0:handle==0xb002?0x808080:handle==0xb003?0x404040:0;
    const auto hatch=gui_.brush_hatches.find(handle);
    brush.hatch=hatch!=gui_.brush_hatches.end()?hatch->second:-1;
    brush.pattern_opaque=dc.mode==2;
    brush.pattern_background=dc.background;
    brush.pattern_color=dc.color;
    brush.brush_origin=dc.brush_origin;
    gui_resolve_draw_colors(gui_,dc,brush);
    return gdi_brush_raster(memory,handle,hdc,brush);
}

bool WindowsServices::raster_draw(GuestMemory& memory,std::uint64_t dc,GuiDraw& draw){
    gui_resolve_draw_colors(gui_,gui_.contexts.at(dc),draw);
    if(!draw.device_coordinates)draw.transform=gui_device_transform(gui_.contexts.at(dc));
    accumulate_dc_bounds(gui_.contexts.at(dc),draw);
    if(gui_.emf_recorders.contains(dc) && icm_profiles_ && gui_.contexts.at(dc).icm_mode==2){
        auto recorded=draw;
        if(const auto mapping=icm_profiles_->drawing_mapping(dc);mapping && !mapping->convert(recorded))return false;
        if(record_metafile_draw(dc,recorded))return true;
    }else if(record_metafile_draw(dc,draw))return true;
    const auto surface=raster_surface(memory,dc);
    if(!surface){
        if(icm_profiles_ && gui_.contexts.at(dc).icm_mode==2)
            if(const auto mapping=icm_profiles_->drawing_mapping(dc))mapping->convert(draw);
        return false;
    }
    const auto pattern=gdi_brush_raster(memory,draw.pattern_brush,dc,draw);
    surface->draw(draw,pattern.get());if(native_gui_ && draw.kind==GuiDraw::Kind::Text && dc>=0x10000000)native_gui_->graphics_text(dc-0x10000000,draw);return true;
}
std::span<const WindowsServiceDescriptor> gdi_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"user32.dll","GrayStringA",9},{"user32.dll","GrayStringW",9},
        {"user32.dll","DrawStateA",10},{"user32.dll","DrawStateW",10},
        {"comctl32.dll","DrawShadowText",9,0,0,0x1f4},{"user32.dll","DrawTextW",5},{"user32.dll","DrawTextA",5},{"user32.dll","DrawTextExW",6},{"user32.dll","DrawTextExA",6},
        {"user32.dll","TabbedTextOutW",8},{"user32.dll","TabbedTextOutA",8},{"user32.dll","GetTabbedTextExtentW",5},{"user32.dll","GetTabbedTextExtentA",5},
        {"user32.dll","FillRect",3},{"user32.dll","FrameRect",3},{"user32.dll","InvertRect",2},{"user32.dll","DrawFocusRect",2},{"user32.dll","DrawEdge",4},{"user32.dll","DrawFrameControl",4},{"gdi32.dll","GdiFlush",0},{"gdi32.dll","BitBlt",9},{"gdi32.dll","StretchBlt",11},{"msimg32.dll","AlphaBlend",11},{"gdi32.dll","GdiAlphaBlend",11},{"msimg32.dll","TransparentBlt",11},{"gdi32.dll","PatBlt",6},{"gdi32.dll","PolyPatBlt",5,0,0,0x1a},{"win32u.dll","NtGdiPolyPatBlt",5,0,0,0x1a},{"gdi32.dll","CreateHatchBrush",2},{"gdi32.dll","Ellipse",5},
        {"user32.dll","DrawIcon",4},{"user32.dll","DrawIconEx",9},
        {"gdi32.dll","SetStretchBltMode",2},{"gdi32.dll","GetStretchBltMode",1},
        {"win32u.dll","NtGdiSetTextJustification",3,0,0,6},
        {"gdi32.dll","SetTextCharacterExtra",2,0,0,2},{"gdi32.dll","SetTextJustification",3,0,0,6},{"gdi32.dll","GetTextCharacterExtra",1},{"gdi32.dll","SetRelAbs",2,0,0,2},{"gdi32.dll","GetRelAbs",2,0,0,2},
        {"gdi32.dll","SetMapperFlags",2,0,0,2},{"gdi32.dll","GetAspectRatioFilterEx",2},{"gdi32.dll","SetICMMode",2,0,0,2},
        {"gdi32.dll","SetColorAdjustment",2},{"gdi32.dll","GetColorAdjustment",2},{"gdi32.dll","SetSystemPaletteUse",2,0,0,2},{"gdi32.dll","GetSystemPaletteUse",1},
        {"gdi32.dll","SetBitmapDimensionEx",4,0,0,6},{"gdi32.dll","GetBitmapDimensionEx",2},{"gdi32.dll","GetRasterizerCaps",2,0,0,2},{"win32u.dll","NtGdiGetRasterizerCaps",2,0,0,2},{"gdi32.dll","SetBrushOrgEx",4},{"gdi32.dll","GetBrushOrgEx",2},{"gdi32.dll","CreatePatternBrush",1},
        {"win32u.dll","NtGdiCreateBitmap",5,0,0,0xf},{"win32u.dll","NtGdiCreateCompatibleBitmap",3,0,0,6},
        {"win32u.dll","NtGdiCreateDIBSection",9,0,0,0x74},
        {"win32u.dll","NtGdiEngCreateBitmap",5,1,0,0x0e},
        {"win32u.dll","NtGdiEngComputeGlyphSet",3,0,0,7},{"win32u.dll","NtGdiUMPDEngFreeUserMem",1},
        {"gdi32.dll","EngComputeGlyphSet",3,0,0,7},{"gdi32.dll","EngFreeMem",1},
        {"win32u.dll","NtGdiEngLockSurface",1},{"win32u.dll","NtGdiEngUnlockSurface",1},
        {"win32u.dll","NtGdiEngDeleteSurface",1},{"win32u.dll","NtGdiEngEraseSurface",3,0,0,4},
        {"win32u.dll","NtGdiEngCopyBits",6},
        {"win32u.dll","NtGdiEngBitBlt",11,0,0,1U<<10},
        {"win32u.dll","NtGdiEngTransparentBlt",8,0,0,0xc0},{"win32u.dll","NtGdiEngAlphaBlend",7},
        {"win32u.dll","NtGdiEngStretchBlt",11,0,0,1U<<10},{"win32u.dll","NtGdiEngStretchBltROP",13,0,0,(1U<<10)|(1U<<12)},
        {"win32u.dll","NtGdiEngPaint",5,0,0,1U<<4},{"win32u.dll","NtGdiEngFillPath",7,0,0,0x60},
        {"win32u.dll","NtGdiEngStrokePath",8,0,0,1U<<7},{"win32u.dll","NtGdiEngStrokeAndFillPath",10,0,0,0x300},
        {"win32u.dll","NtGdiEngLineTo",9,0,0,0x178},
        {"win32u.dll","NtGdiEngGradientFill",10,0,0,0x250},
        {"win32u.dll","NtGdiEngPlgBlt",11,0,0,1U<<10},
        {"win32u.dll","NtGdiEngCreateClip",0},{"win32u.dll","NtGdiEngDeleteClip",1},
        {"win32u.dll","NtGdiCLIPOBJ_cEnumStart",5,0,0,0x1e},{"win32u.dll","NtGdiCLIPOBJ_bEnum",3,0,0,2},
        {"win32u.dll","NtGdiCLIPOBJ_ppoGetPath",1},{"win32u.dll","NtGdiEngDeletePath",1},
        {"win32u.dll","NtGdiPATHOBJ_vEnumStart",1},{"win32u.dll","NtGdiPATHOBJ_bEnum",2},
        {"win32u.dll","NtGdiPATHOBJ_vGetBounds",2},
        {"win32u.dll","NtGdiPATHOBJ_vEnumStartClipLines",4},{"win32u.dll","NtGdiPATHOBJ_bEnumClipLines",3,0,0,1U<<1},
        {"win32u.dll","NtGdiEngCreatePalette",6,0,0,0x3b},{"win32u.dll","NtGdiEngDeletePalette",1},
        {"win32u.dll","NtGdiXLATEOBJ_iXlate",2,0,0,2},{"win32u.dll","NtGdiXLATEOBJ_cGetPalette",4,0,0,6},
        {"win32u.dll","NtGdiGetColorSpaceforBitmap",1},{"win32u.dll","NtGdiMonoBitmap",1},
        {"win32u.dll","NtGdiCreatePaletteInternal",2,0,0,0x2},{"win32u.dll","NtGdiDoPalette",6,0,0,0x36},
        {"win32u.dll","NtGdiHT_Get8BPPFormatPalette",4,0,0,0xe},{"win32u.dll","NtGdiHT_Get8BPPMaskPalette",6,0,0,0x3e},
        {"win32u.dll","NtGdiSelectBitmap",2},{"win32u.dll","NtGdiSelectBrush",2},
        {"win32u.dll","NtGdiSelectPen",2},{"win32u.dll","NtGdiSelectFont",2},
        {"win32u.dll","NtGdiGetDCforBitmap",1},{"win32u.dll","NtGdiDeleteObjectApp",1},
        {"win32u.dll","NtGdiOpenDCW",9,0,0,0x38},{"win32u.dll","NtGdiMakeInfoDC",2,0,0,2},
        {"win32u.dll","NtGdiCreateSolidBrush",2,0,0,1},{"win32u.dll","NtGdiCreateHatchBrushInternal",3,0,0,7},
        {"win32u.dll","NtGdiCreatePatternBrushInternal",3,0,0,6},{"win32u.dll","NtGdiGetObjectBitmapHandle",2},
        {"gdi32.dll","GetBitmapBits",3},{"gdi32.dll","SetBitmapBits",3},{"gdi32.dll","CreateBrushIndirect",1},
        {"win32u.dll","NtGdiGetDeviceGammaRamp",2},{"win32u.dll","NtGdiSetDeviceGammaRamp",2},
        {"gdi32.dll","GetDeviceGammaRamp",2},{"gdi32.dll","SetDeviceGammaRamp",2},
        {"gdi32.dll","SelectPalette",3},{"gdi32.dll","RealizePalette",1},{"gdi32.dll","CreatePalette",1},
        {"gdi32.dll","GetPaletteEntries",4},{"gdi32.dll","SetPaletteEntries",4},{"gdi32.dll","ResizePalette",2},
        {"gdi32.dll","GetDIBColorTable",4},{"gdi32.dll","SetDIBColorTable",4},
        {"gdi32.dll","CreateHalftonePalette",1},{"gdi32.dll","GetSystemPaletteEntries",4},
        {"gdi32.dll","AnimatePalette",4},{"gdi32.dll","GetNearestPaletteIndex",2},{"gdi32.dll","GetNearestColor",2},
        {"gdi32.dll","UnrealizeObject",1},{"gdi32.dll","UpdateColors",1},
        {"gdi32.dll","GetBkMode",1},{"gdi32.dll","GetBkColor",1},{"gdi32.dll","GetTextColor",1},{"gdi32.dll","GetTextAlign",1},
        {"gdi32.dll","CreateBitmap",5},{"gdi32.dll","CreateDIBSection",6},{"gdi32.dll","TranslateCharsetInfo",3},{"gdi32.dll","CreateDCA",4},{"gdi32.dll","CreateDCW",4},{"gdi32.dll","CreateICA",4},{"gdi32.dll","CreateICW",4},{"gdi32.dll","CreateCompatibleDC",1},{"gdi32.dll","DeleteDC",1},{"gdi32.dll","CreateCompatibleBitmap",3},
        {"gdi32.dll","SelectObject",2},{"gdi32.dll","DeleteObject",1},{"gdi32.dll","SetTextAlign",2},{"gdi32.dll","SetTextColor",2},{"gdi32.dll","SetBkColor",2},{"gdi32.dll","SetBkMode",2},
        {"msimg32.dll","GradientFill",6,0,0,52},{"gdi32.dll","GdiGradientFill",6,0,0,52},
        {"win32u.dll","NtGdiBitBlt",11,0,0,0x7de},{"win32u.dll","NtGdiStretchBlt",12,0,0,0xfde},
        {"win32u.dll","NtGdiAlphaBlend",12,0,0,0x7de},
        {"win32u.dll","NtGdiDrawStream",3,0,0,2},
        {"win32u.dll","NtGdiExtTextOutW",9,0,0,0x14e},
        {"gdi32.dll","ExtTextOutA",8},{"gdi32.dll","ExtTextOutW",8},{"gdi32.dll","TextOutA",5},{"gdi32.dll","TextOutW",5},
        {"gdi32.dll","GetPixel",3},{"gdi32.dll","SetPixel",4},{"gdi32.dll","MoveToEx",4},{"gdi32.dll","LineTo",3},{"gdi32.dll","Polyline",3},
        {"gdi32.dll","Rectangle",5},
        {"gdi32.dll","GdiGetBatchLimit",0},{"gdi32.dll","GdiSetBatchLimit",1}
    };return table;
}
#include "windows_gdi_gradient_raster.inc"
#include "windows_gdi_driver_surface.inc"
std::optional<std::uint32_t> WindowsServices::invoke_gdi(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol=="EngComputeGlyphSet" || service.symbol=="EngFreeMem" || service.symbol=="NtGdiUMPDEngFreeUserMem" ||
       service.symbol.starts_with("NtGdiEng") || service.symbol.starts_with("NtGdiCLIPOBJ_") ||
       service.symbol.starts_with("NtGdiPATHOBJ_") || service.symbol.starts_with("NtGdiXLATEOBJ_"))
        return invoke_gdi_driver_surface(state,memory,service);
    const WindowsCall arg(state,memory,service);auto symbol=service.symbol;const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};const auto si=[&](unsigned i){return std::bit_cast<std::int32_t>(d(i));};std::uint64_t result=0;
    const bool nt_bit=symbol=="NtGdiBitBlt",nt_stretch=symbol=="NtGdiStretchBlt";
    const bool native_text=symbol=="NtGdiExtTextOutW";
    if(native_text)symbol="ExtTextOutW"; // 字串及字形索引均為 16 位元；末參數碼頁不重新解碼輸入。
    if(nt_bit || nt_stretch || symbol=="NtGdiAlphaBlend" || symbol=="NtGdiCreateBitmap" || symbol=="NtGdiCreateCompatibleBitmap")symbol.remove_prefix(5);
    if(symbol=="NtGdiCreateHatchBrushInternal")symbol="CreateHatchBrush";
    if(symbol=="NtGdiCreatePatternBrushInternal")symbol="CreatePatternBrush";
    if(symbol=="NtGdiGetDeviceGammaRamp" || symbol=="NtGdiSetDeviceGammaRamp" || symbol=="NtGdiPolyPatBlt")symbol.remove_prefix(5);
    if(symbol=="NtGdiGetRasterizerCaps")symbol="GetRasterizerCaps";
    if(trace_gdi_calls()){
        std::fprintf(stderr,"[gdi-call] unix=%.6f pid=%llu thread=%llu action=%.*s",trace_gdi_time(),static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(threads_.current),static_cast<int>(symbol.size()),symbol.data());
        for(unsigned i=0;i<std::min(service.arguments,12U);++i)std::fprintf(stderr," a%u=%llx",i,static_cast<unsigned long long>(arg(i)));
        std::fprintf(stderr,"\n");
    }
    try {
    const auto window=arg(0)>=0x10000000?gui_.windows.find(arg(0)-0x10000000):gui_.windows.end();
    const bool known_dc=arg(0) && (gui_.contexts.contains(arg(0)) || gui_.dc_objects.contains(arg(0)) || window!=gui_.windows.end());
    if(symbol=="NtGdiCreateSolidBrush"){
        result=nested_service(state,memory,"gdi32.dll","CreateSolidBrush",{d(0)});
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="NtGdiGetObjectBitmapHandle"){
        const auto brush=arg(0);
        if(known_gdi_brush(gui_,brush)){
            const auto usage=gui_.brush_pattern_usage(brush);
            memory.check(GuestAddress{arg(1)},4,Access::Write);
            if(const auto old=gui_.brush_bitmap_handles.find(brush);old!=gui_.brush_bitmap_handles.end())result=old->second;
            else if(const auto source=gui_.brush_patterns.find(brush);source!=gui_.brush_patterns.end()){
                // 先配置索引，再搬移既有節點；不複製圖樣或客體位址。
                const auto handle=gui_.next_object;
                gui_.brush_bitmap_handles.emplace(brush,handle);
                auto node=gui_.brush_patterns.extract(source);node.key()=handle;
                gui_.bitmaps.insert(std::move(node));
                rasters_.erase(brush);
                result=gui_.next_object++;
            }
            memory.store(GuestAddress{arg(1)},32,usage==GuiState::bitmap_pattern_usage?0:usage);
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="NtGdiMonoBitmap"){
        const auto bitmap=gui_.bitmaps.find(arg(0));
        // 新記憶體 DC 選用的系統點陣圖是一張 1×1 的單色圖。
        arg.return_to(state,arg(0)==0xb015 || (bitmap!=gui_.bitmaps.end() && bitmap->second.bits_per_pixel==1));
        return std::nullopt;
    }
    if(symbol=="NtGdiGetColorSpaceforBitmap"){
        if(icm_profiles_ && gui_.bitmaps.contains(arg(0))){
            const auto it=icm_profiles_->bitmap_color_spaces.find(arg(0));
            if(it!=icm_profiles_->bitmap_color_spaces.end())result=it->second;
        }
        arg.return_to(state,result);
        return std::nullopt;
    }
    if(symbol=="NtGdiGetDCforBitmap"){
        if(gui_.bitmaps.contains(arg(0))){
            for(const auto& [handle,context]:gui_.contexts){
                if(!context.information && context.bitmap==arg(0)){result=handle;break;}
            }
        }
        arg.return_to(state,result);
        return std::nullopt;
    }
    if(symbol=="NtGdiMakeInfoDC"){
        const auto handle=arg(0);
        const auto context=gui_.contexts.find(handle);
        const bool set=d(1)!=0;
        if(context==gui_.contexts.end())last_error_=6;
        else if(handle==0x10000000U || context->second.display || window!=gui_.windows.end() ||
                is_printer_dc(handle) || gui_.emf_recorders.contains(handle))last_error_=50;
        else if(set){
            if(context->second.information)last_error_=87;
            else if(flush_gdi_batch(memory)){
                gdi_driver_surfaces(processes_,true)->temporary_information_dcs.emplace(handle,context->second.bitmap);
                context->second.bitmap=0;
                context->second.information=true;
                result=1;
            }
        }else{
            if(auto* objects=gdi_driver_surfaces(processes_)){
                auto saved=objects->temporary_information_dcs.extract(handle);
                if(saved){
                    context->second.bitmap=saved.mapped();
                    context->second.information=false;
                    result=1;
                }
            }
            if(!result)last_error_=87;
        }
        arg.return_to(state,result);
        return std::nullopt;
    }
    if(symbol=="NtGdiDeleteObjectApp")
        symbol=known_dc?"DeleteDC":"DeleteObject";
    const bool native_palette=service.symbol=="NtGdiDoPalette";
    if(native_palette){
        // iFunc 決定來源物件、資料格式及讀寫方向；start 和 count 只有低 16 位有效。
        constexpr std::array<std::string_view,6> operations{
            "AnimatePalette","SetPaletteEntries","GetPaletteEntries","GetSystemPaletteEntries",
            "GetDIBColorTable","SetDIBColorTable"};
        if(d(4)>=operations.size()){arg.return_to(state,0);return std::nullopt;}
        symbol=operations[d(4)];
    }
#include "gdi_palette_handlers.inc"
    const bool native_open=symbol=="NtGdiOpenDCW";
    const bool uses_dc=!native_open && symbol!="GdiFlush" && symbol!="GdiGetBatchLimit" && symbol!="GdiSetBatchLimit" && symbol!="CreateBrushIndirect" && symbol!="CreateHatchBrush" && symbol!="CreatePatternBrush" && symbol!="CreateBitmap" && symbol!="CreateDIBSection" && symbol!="CreatePen" && symbol!="DeleteObject" && symbol!="TranslateCharsetInfo" && symbol!="CreateDCA" && symbol!="CreateDCW" && symbol!="CreateICA" && symbol!="CreateICW" && symbol!="CreateCompatibleDC" && symbol!="DeleteDC" && symbol!="GetBitmapBits" && symbol!="SetBitmapBits";
    // 非 HDC 參數、未知 handle 與 DeleteDC 使用局部狀態，不能讓查詢製造有效 DC。
    GuiDc unused_dc;auto existing_dc=gui_.contexts.find(arg(0));
    if(uses_dc && known_dc && existing_dc==gui_.contexts.end())existing_dc=gui_.contexts.try_emplace(arg(0)).first;
    auto& dc=uses_dc && known_dc?existing_dc->second:unused_dc;
    if(dc.information && (symbol=="SetPixel" || symbol=="GetPixel")){
        last_error_=6;arg.return_to(state,UINT32_MAX);return std::nullopt;
    }
    if(window!=gui_.windows.end() && !gui_.dc_objects.contains(arg(0))) {dc.color=window->second.text_color;dc.mode=window->second.background_mode;}
    const bool formatted_text=symbol.starts_with("DrawText") || symbol=="DrawShadowText";
    const bool text_calculation=formatted_text && (d(4)&0x400U) && (symbol.starts_with("DrawTextEx") || !(d(4)&0x80U));
    if(is_printer_dc(arg(0)) && !printer_drawing_enabled(arg(0)) && (symbol=="FillRect" || symbol=="FrameRect" || symbol=="InvertRect" || symbol=="DrawFocusRect" || symbol=="DrawEdge" || symbol=="DrawFrameControl" || symbol=="SetPixel" || symbol=="LineTo" || symbol=="Polyline" || symbol=="Rectangle" || symbol=="Ellipse" || symbol.find("Blt")!=symbol.npos || symbol.find("Blend")!=symbol.npos || symbol.starts_with("TextOut") || symbol.starts_with("ExtTextOut") || (formatted_text && !text_calculation) || symbol.starts_with("TabbedTextOut") || symbol.starts_with("DrawIcon")) && !prepare_legacy_printer_page(memory,arg(0))){arg.return_to(state,symbol=="SetPixel"?UINT32_MAX:0);return std::nullopt;}
    if(const auto pen=gui_.pen_definitions.find(dc.pen);pen!=gui_.pen_definitions.end() && (pen->second.extended || pen->second.style!=0) && (symbol=="LineTo" || symbol=="Polyline" || symbol=="Rectangle" || symbol=="Ellipse"))return invoke_gdi_path(state,memory,service);
    if(dc.path.state==1){
        if(symbol=="MoveToEx" || symbol=="LineTo" || symbol=="Polyline" || symbol=="Rectangle" || symbol=="Ellipse")return invoke_gdi_path(state,memory,service);
        if(symbol.starts_with("TextOut") || symbol.starts_with("ExtTextOut") || (formatted_text && !text_calculation) || symbol.starts_with("TabbedTextOut")){last_error_=50;arg.return_to(state,0);return std::nullopt;}
    }
    if(symbol=="GrayStringA" || symbol=="GrayStringW")return invoke_gray_string(state,memory,service);
    if(symbol=="DrawStateA" || symbol=="DrawStateW")return invoke_draw_state(state,memory,service);
    if(formatted_text || symbol.starts_with("TabbedTextOut") || symbol.starts_with("GetTabbedTextExtent"))return invoke_gdi_text(state,memory,service);
    if(symbol=="GetDIBColorTable" || symbol=="SetDIBColorTable"){
        const bool set=symbol=="SetDIBColorTable";const auto selected=gui_.bitmaps.find(dc.bitmap);
        if(!known_dc)last_error_=6;
        else if(selected==gui_.bitmaps.end() || selected->second.bits_per_pixel>8 ||
                selected->second.dib_palette.empty() || (set && !selected->second.dib_address))last_error_=87;
        else {auto& bitmap=selected->second;const auto start=native_palette?static_cast<std::uint16_t>(d(1)):d(1);
            if(start<bitmap.dib_palette.size()){
                const auto count=std::min<std::size_t>(native_palette?static_cast<std::uint16_t>(d(2)):d(2),bitmap.dib_palette.size()-start);
                if(count && !arg(3))last_error_=87;
                else if(count){
                    memory.check(GuestAddress{arg(3)},count*4,set?Access::Read:Access::Write);
                    if(set){
                        std::vector<std::uint32_t> colors;colors.reserve(count);
                        for(std::size_t i=0;i<count;++i){const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+i*4},32));
                            colors.push_back(((value>>16)&255)|(value&0xff00)|((value&255)<<16));}
                        // 先完成舊色表的繪圖，再以相同索引 backing 重新解碼；色表變動不改寫索引。
                        sync_raster_bitmap(memory,dc.bitmap);
                        std::copy(colors.begin(),colors.end(),bitmap.dib_palette.begin()+start);
                        import_dib_bitmap(memory,dc.bitmap);bitmap.dib_upload_pending=true;bitmap.resource_id=0;
                        rasters_.erase(dc.bitmap);raster_shared_.erase(dc.bitmap);
                    }else for(std::size_t i=0;i<count;++i){const auto value=bitmap.dib_palette[start+i];
                        memory.store(GuestAddress{arg(3)+i*4},32,((value>>16)&255)|(value&0xff00)|((value&255)<<16));}
                    result=count;
                }
            }
        }
    }else if(symbol=="GetDeviceGammaRamp" || symbol=="SetDeviceGammaRamp"){
        if(!known_dc)last_error_=6;
        else if(!arg(1))last_error_=87;
        else if(is_printer_dc(arg(0)) || (!dc.display && arg(0)!=0x10000000 && window==gui_.windows.end()) || !native_gui_)last_error_=50;
        else {
            if(!runtime_.network.external_io)throw HostCallFault("原生 gamma ramp 不支援 deterministic compare");
            const bool set=symbol=="SetDeviceGammaRamp";memory.check(GuestAddress{arg(1)},1536,set?Access::Read:Access::Write);
            if(set){
                std::array<std::uint16_t,768> ramp{};bool readable=true;
                for(unsigned c=0;c<3;++c)for(unsigned i=0;i<256;++i){const auto at=c*256+i;ramp[at]=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(1)+2ULL*at},16));
                    // Windows 亦會忽略可能令整個畫面不可讀的曲線；採用單調且偏差不超過半量程的子集。
                    const auto delta=static_cast<int>(ramp[at])-static_cast<int>(i*257);if(std::abs(delta)>32768 || (i && ramp[at]<ramp[at-1]))readable=false;
                }
                if(!readable)result=1; // 已辨識的 Windows 保護行為：不套用、不回報 API 失敗。
                else if(native_gui_->set_gamma_ramp(ramp))result=1;else last_error_=50;
            }else if(const auto ramp=native_gui_->gamma_ramp()){
                for(unsigned i=0;i<768;++i)memory.store(GuestAddress{arg(1)+2ULL*i},16,(*ramp)[i]);result=1;
            }else last_error_=50;
        }
    }
    else if(symbol=="GdiFlush")result=flush_gdi_batch(memory);
    else if(symbol=="GdiGetBatchLimit" || symbol=="GdiSetBatchLimit"){
        (void)flush_gdi_batch(memory);
        if(symbol=="GdiGetBatchLimit")result=gdi_batch_limit(memory);
        else result=gdi_batch_limit(memory,d(0));
    }
    else if(symbol=="CreateBrushIndirect"){
        if(!arg(0))last_error_=87;
        else {
            memory.check(GuestAddress{arg(0)},x86_?12:16,Access::Read);
            const auto style=memory.load(GuestAddress{arg(0)},32),color=memory.load(GuestAddress{arg(0)+4},32),hatch=memory.load(GuestAddress{arg(0)+8},x86_?32:64);
            const auto forward=[&](std::string_view target,std::vector<std::uint64_t> arguments){start_callbacks(state,memory,{{resolve("gdi32.dll",target).value,std::move(arguments)}},Continuation::ReturnCallback);};
            if(style==0){forward("CreateSolidBrush",{color});return std::nullopt;}
            if(style==1)result=0xb005;
            else if(style==2){forward("CreateHatchBrush",{hatch,color});return std::nullopt;}
            else if(style==3 || style==7){forward("CreatePatternBrush",{hatch});return std::nullopt;}
            // BS_DIBPATTERN：lbHatch 為 packed DIB 的 HGLOBAL；BS_DIBPATTERNPT：為 packed DIB 指標；lbColor 為 iUsage。
            else if(style==5){forward("CreateDIBPatternBrush",{hatch,color});return std::nullopt;}
            else if(style==6){forward("CreateDIBPatternBrushPt",{hatch,color});return std::nullopt;}
            else last_error_=style==8?50:87;
        }
    }
    else if(symbol=="CreateHatchBrush"){
        if(d(0)>=12)last_error_=87;
        else if(d(0)>=6)result=nested_service(state,memory,"gdi32.dll","CreateSolidBrush",{d(1)});
        else{
            result=gui_.next_object;
            gui_.brush_hatches.emplace(result,si(0));
            try{gui_.brushes.emplace(result,d(1));}catch(...){gui_.brush_hatches.erase(result);throw;}
            ++gui_.next_object;
        }
    }
    else if(symbol=="CreatePatternBrush"){
        const auto bitmap=gui_.bitmaps.find(arg(0));
        if(bitmap==gui_.bitmaps.end())last_error_=6;
        else{
            sync_raster_bitmap(memory,arg(0));
            const auto& model=bitmap->second;
            GuiBitmap copy{model.width,model.height,model.pixels};
            copy.bits_per_pixel=model.bits_per_pixel;copy.dib_masks=model.dib_masks;
            copy.dib_palette=model.dib_palette;copy.dib_compression=model.dib_compression;
            copy.stride=(model.width*model.bits_per_pixel+31)/32*4;
            copy.signed_height=model.signed_height;
            std::vector<std::uint8_t> raw;
            if(model.dib_address){
                raw.resize(static_cast<std::size_t>(copy.stride)*copy.height);
                memory.read(GuestAddress{model.dib_address},raw);
            }
            result=create_pattern_brush(state,memory,std::move(copy),raw,arg(0),std::nullopt);
        }
    }
    else if(symbol=="GetBitmapBits" || symbol=="SetBitmapBits"){
        const bool set=symbol=="SetBitmapBits";const auto found=gui_.bitmaps.find(arg(0));
        if(found==gui_.bitmaps.end())last_error_=6;
        else {
            auto& bitmap=found->second;const auto bpp=bitmap.bits_per_pixel;
            if(bpp!=1 && bpp!=4 && bpp!=8 && bpp!=16 && bpp!=24 && bpp!=32)last_error_=50;
            else {
                const auto pixel_bytes=(bitmap.width*bpp+7)/8;
                const auto stride=(bitmap.width*bpp+15)/16*2;const auto size=static_cast<std::size_t>(stride)*bitmap.height;
                const auto count=!set && si(1)<0?size:std::min<std::size_t>(d(1),size);
                if(!set && !arg(2))result=size;
                else if(set && !arg(2))last_error_=87;
                else if(count){
                    memory.check(GuestAddress{arg(2)},count,set?Access::Read:Access::Write);sync_raster_bitmap(memory,arg(0));
                    dib_scratch_.assign(size,0);std::vector<std::uint8_t> backing;
                    const auto palette=bitmap.dib_palette.empty()?gui_dib_palette(bpp):bitmap.dib_palette;
                    const DibRowCodec codec(bpp,bitmap.dib_masks,palette);
                    if(bitmap.dib_address){backing.resize(static_cast<std::size_t>(bitmap.stride)*bitmap.height);memory.read(GuestAddress{bitmap.dib_address},backing);
                        for(std::uint32_t y=0;y<bitmap.height;++y){const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
                            std::copy_n(backing.begin()+static_cast<std::ptrdiff_t>(row*bitmap.stride),pixel_bytes,dib_scratch_.begin()+static_cast<std::ptrdiff_t>(y*stride));}}
                    else for(std::uint32_t y=0;y<bitmap.height;++y)
                        if(!codec.encode(std::span(bitmap.pixels).subspan(static_cast<std::size_t>(y)*bitmap.width,bitmap.width),std::span(dib_scratch_).subspan(static_cast<std::size_t>(y)*stride,stride)))throw HostCallFault("Bitmap 掃描列長度不符");
                    if(!set){memory.write(GuestAddress{arg(2)},std::span(dib_scratch_).first(count));result=count;}
                    else {
                        memory.read(GuestAddress{arg(2)},std::span(dib_scratch_).first(count));auto pixels=bitmap.pixels;
                        for(std::uint32_t y=0;y<bitmap.height;++y)
                            if(!codec.decode(std::span(dib_scratch_).subspan(static_cast<std::size_t>(y)*stride,stride),std::span(pixels).subspan(static_cast<std::size_t>(y)*bitmap.width,bitmap.width)))throw HostCallFault("Bitmap 掃描列或色表索引不合法");
                        if(bitmap.dib_address){memory.check(GuestAddress{bitmap.dib_address},backing.size(),Access::Write);
                            for(std::uint32_t y=0;y<bitmap.height;++y){const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
                                // WORD 與 DWORD 行距的 padding 沒有像素對應，保留 DIB 原資料。
                                std::copy_n(dib_scratch_.begin()+static_cast<std::ptrdiff_t>(y*stride),pixel_bytes,backing.begin()+static_cast<std::ptrdiff_t>(row*bitmap.stride));}
                            memory.write(GuestAddress{bitmap.dib_address},backing);}
                        if(const auto cached=rasters_.find(arg(0));cached!=rasters_.end()){
                            if(raster_shared_.contains(arg(0))){auto replacement=make_hardware_raster(bitmap.width,bitmap.height,pixels);replacement->upload(pixels,true);cached->second=std::move(replacement);raster_shared_.erase(arg(0));}
                            else cached->second->upload(pixels,true);
                        }
                        bitmap.pixels=std::move(pixels);bitmap.resource_id=0;bitmap.raw_alpha=bpp==32;bitmap.dib_upload_pending=false;result=count;
                    }
                }
            }
        }
    }
    else if(symbol=="SetTextCharacterExtra" || symbol=="GetTextCharacterExtra"){
        // 每個字元後加上的間距（邏輯單位）：TextOut／ExtTextOut（未給 lpDx 時）與 GetTextExtentPoint 一併計入；失敗回 0x80000000。
        if(!known_dc){last_error_=6;result=0x80000000U;}
        else {result=static_cast<std::uint32_t>(dc.char_extra);if(symbol.starts_with("Set"))dc.char_extra=si(1);}
    }
    else if(symbol=="SetTextJustification" || symbol=="NtGdiSetTextJustification"){
        // (hdc, nBreakExtra, nBreakCount)：斷字數 0 即取消對齊；分攤方式與字元間距共用 gui_text_spacing。
        if(!known_dc){last_error_=6;result=0;}
        else {dc.break_count=std::max(si(2),0);dc.break_extra=dc.break_count?si(1):0;result=1;}
    }
    else if(symbol=="SetRelAbs" || symbol=="GetRelAbs"){
        // ABSOLUTE 1／RELATIVE 2；Win32 的線條座標不受此模式影響，只保存並回報。
        if(!known_dc)last_error_=6;else if(symbol=="SetRelAbs" && d(1)!=1 && d(1)!=2)last_error_=87;
        else {result=dc.rel_abs;if(symbol=="SetRelAbs")dc.rel_abs=d(1);}
    }
    else if(symbol=="SetMapperFlags" || symbol=="GetAspectRatioFilterEx"){
        // ASPECT_FILTERING（1）啟用時，字型對應只考慮與裝置長寬比相符的字型；顯示裝置的長寬比為 1:1。
        if(!known_dc){last_error_=6;result=symbol=="SetMapperFlags"?0xffffffffU:0;}
        else if(symbol=="SetMapperFlags"){result=dc.mapper_flags;dc.mapper_flags=d(1)&1U;}
        else if(!arg(1))last_error_=87;
        else {const std::uint32_t aspect=dc.mapper_flags?1U:0U;memory.store(GuestAddress{arg(1)},32,aspect);memory.store(GuestAddress{arg(1)+4},32,aspect);result=1;}
    }
    else if(symbol=="SetICMMode"){
        // ICM_OFF 1、ICM_ON 2、ICM_QUERY 3、ICM_DONE_OUTSIDEDC 4；QUERY 回目前模式，其餘回傳設定前模式。
        if(!known_dc)last_error_=6;else if(d(1)<1 || d(1)>4)last_error_=87;
        else if(d(1)==3)result=dc.icm_mode;
        else {
            const auto previous=dc.icm_mode;dc.icm_mode=d(1);
            if(dc.icm_mode==2 && !IcmStore(*this,state,memory).refresh_dc_colors(arg(0)))dc.icm_mode=previous;
            else result=previous;
        }
    }
    else if(symbol=="SetColorAdjustment" || symbol=="GetColorAdjustment"){
        // COLORADJUSTMENT（24 位元組）：StretchBlt 的 HALFTONE 模式使用；設定時依文件範圍檢查各欄位。
        if(!known_dc)last_error_=6;else if(!arg(1))last_error_=87;
        else if(symbol=="GetColorAdjustment"){memory.check(GuestAddress{arg(1)},24,Access::Write);for(unsigned i=0;i<12;++i)memory.store(GuestAddress{arg(1)+2*i},16,dc.color_adjustment[i]);result=1;}
        else {
            std::array<std::uint16_t,12> value{};for(unsigned i=0;i<12;++i)value[i]=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(1)+2*i},16));
            const auto in=[](std::int32_t v,std::int32_t low,std::int32_t high){return v>=low && v<=high;};const auto signed_at=[&](unsigned i){return static_cast<std::int32_t>(static_cast<std::int16_t>(value[i]));};
            const bool valid=value[0]==24 && !(value[1]&~3U) && value[2]<=8 && in(value[3],2500,65000) && in(value[4],2500,65000) && in(value[5],2500,65000) &&
                value[6]<=4000 && in(value[7],6000,10000) && in(signed_at(8),-100,100) && in(signed_at(9),-100,100) && in(signed_at(10),-100,100) && in(signed_at(11),-100,100);
            if(!valid)last_error_=87;else {dc.color_adjustment=value;result=1;}
        }
    }
    else if(symbol=="SetSystemPaletteUse" || symbol=="GetSystemPaletteUse"){
        // SYSPAL_STATIC 1、NOSTATIC 2、NOSTATIC256 3；系統範圍的設定，失敗回 SYSPAL_ERROR（0）。
        if(!known_dc)last_error_=6;else if(symbol=="SetSystemPaletteUse" && (d(1)<1 || d(1)>3))last_error_=87;
        else if(!(nested_service(state,memory,"gdi32.dll","GetDeviceCaps",{arg(0),38}) & 0x100))last_error_=50;
        else {result=gui_.system_palette_use;if(symbol=="SetSystemPaletteUse")gui_.system_palette_use=d(1);}
    }
    else if(symbol=="SetBitmapDimensionEx" || symbol=="GetBitmapDimensionEx"){
        // 0.1 mm 單位的點陣圖實體尺寸，只供應用程式記錄；Set 可選擇回傳先前尺寸。
        const auto found=gui_.bitmaps.find(arg(0));const auto output=arg(symbol.starts_with("Set")?3:1);
        if(found==gui_.bitmaps.end())last_error_=6;
        else {
            if(output){memory.check(GuestAddress{output},8,Access::Write);memory.store(GuestAddress{output},32,static_cast<std::uint32_t>(found->second.dimension[0]));memory.store(GuestAddress{output+4},32,static_cast<std::uint32_t>(found->second.dimension[1]));}
            if(symbol.starts_with("Set"))found->second.dimension={si(1),si(2)};
            result=symbol.starts_with("Set") || output?1:0;if(!result)last_error_=87;
        }
    }
    else if(symbol=="GetRasterizerCaps"){
        // RASTERIZER_STATUS：nSize 6、wFlags＝TT_AVAILABLE｜TT_ENABLED、nLanguageID 0；只複製呼叫端給的大小。
        if(!arg(0) || !d(1))last_error_=87;
        else {const std::array<std::uint8_t,6> status{6,0,3,0,0,0};memory.write(GuestAddress{arg(0)},std::span(status).first(std::min<std::size_t>(d(1),6)));result=1;}
    }
    else if(symbol=="SetStretchBltMode" || symbol=="GetStretchBltMode"){
        if(!known_dc)last_error_=6;else if(symbol=="SetStretchBltMode" && (d(1)<1 || d(1)>4))last_error_=87;
        else {result=dc.stretch_mode;if(symbol=="SetStretchBltMode")dc.stretch_mode=d(1);}
    }
    else if(symbol=="SetBrushOrgEx" || symbol=="GetBrushOrgEx"){
        const bool set=symbol=="SetBrushOrgEx";const auto pointer=arg(set?3:1);
        if(!known_dc)last_error_=6;else if(!set && !pointer)last_error_=87;
        else {if(pointer){memory.check(GuestAddress{pointer},8,Access::Write);for(unsigned i=0;i<2;++i)memory.store(GuestAddress{pointer+i*4},32,static_cast<std::uint32_t>(dc.brush_origin[i]));}
            if(set)dc.brush_origin={si(1),si(2)};result=1;
        }
    }
#include "windows_gdi_gradient.inc"
#include "windows_gdi_draw_stream.inc"
    else if(symbol=="BitBlt" || symbol=="StretchBlt" || (symbol=="AlphaBlend" || symbol=="GdiAlphaBlend") || symbol=="TransparentBlt" || symbol=="PatBlt" || symbol=="PolyPatBlt"){
        const bool poly=symbol=="PolyPatBlt";
        const bool pat=poly || symbol=="PatBlt",stretch=symbol!="BitBlt" && !pat,alpha=(symbol=="AlphaBlend" || symbol=="GdiAlphaBlend"),transparent=symbol=="TransparentBlt";
        const auto mode=d(poly?1:pat?5:stretch?10:8),rop=alpha || transparent?0xccU:(mode>>16)&255U;
        const bool reads_source=((rop^(rop>>2))&0x33U)!=0,reads_pattern=((rop^(rop>>4))&15U)!=0;
        const auto transfer=[&](std::int32_t x,std::int32_t y,std::int32_t width,std::int32_t height,std::uint64_t brush_handle){
            bool transferred=false;
            const auto sx=pat?0:si(6),sy=pat?0:si(7),sw=stretch?si(8):width,sh=stretch?si(9):height;
            const auto destination=blit_rect(x,y,width,height);
            const auto source=reads_source?blit_rect(sx,sy,sw,sh):std::optional{GuiRect{}};
            if(!known_dc || (!pat && reads_source && !gui_.contexts.contains(arg(5)))){if(!nt_bit)last_error_=6;}
            else if((pat && reads_source) || (alpha && (mode&0xff00ffffU & ~0x01000000U)) || ((alpha || transparent) && (width<=0 || height<=0 || sw<=0 || sh<=0)))last_error_=87;
            else if(!alpha && !transparent && (mode&0x40000000U))last_error_=50; // CAPTUREBLT 需要視窗合成後端。
            else if(!width || !height || (reads_source && (!sw || !sh)))transferred=true;
            else if(!destination || !source)last_error_=87;
            else if(reads_pattern && brush_handle==0xb005)transferred=true;
            else if(pat && gui_.emf_recorders.contains(arg(0))){
                // 中繼檔錄製 DC 沒有點陣表面：PatBlt 只讀 pattern 與目的地，以等價 ROP2（真值表 P*2+D）錄成填色。
                GuiDraw fill;fill.kind=GuiDraw::Kind::Fill;const auto handle=brush_handle;
                fill.color=handle==0xb012?dc.dc_brush_color:gui_.brushes.contains(handle)?gui_.brushes.at(handle):handle==0xb000?0xffffff:handle==0xb001?0xc0c0c0:handle==0xb002?0x808080:handle==0xb003?0x404040:0;
                fill.hatch=gui_.brush_hatches.contains(handle)?gui_.brush_hatches.at(handle):-1;fill.pattern_opaque=dc.mode==2;fill.pattern_background=dc.background;fill.pattern_color=dc.color;fill.brush_origin=dc.brush_origin;
                if(const auto* pattern=gui_.brush_pattern(handle)){fill.pattern_brush=handle;fill.pattern_monochrome=pattern->bits_per_pixel==1;}
                std::uint32_t truth=0;for(unsigned pattern_bit=0;pattern_bit<2;++pattern_bit)for(unsigned target_bit=0;target_bit<2;++target_bit)if((rop>>(pattern_bit*4+target_bit))&1U)truth|=1U<<(pattern_bit*2+target_bit);fill.rop2=truth+1;
                const auto [x0,y0,x1,y1]=*destination;fill.x=std::min(x0,x1);fill.y=std::min(y0,y1);fill.right=std::max(x0,x1);fill.bottom=std::max(y0,y1);
                fill.clipped=dc.clipped;fill.clip=dc.clip;fill.excluded=dc.excluded;
                if(raster_draw(memory,arg(0),fill))transferred=true;else last_error_=50;
            }
            else {
                auto src=reads_source?raster_surface(memory,arg(5),false):std::shared_ptr<RasterSurface>{};
                if(reads_source && !src)last_error_=50;
                else {
                    RasterBlit options;options.operation=rop;options.transparent=transparent?mode&0xffffffU:UINT32_MAX;
                    const auto pattern=reads_pattern?gdi_blit_pattern(memory,arg(0),dc,brush_handle,options.brush):nullptr;
                    auto target_dc=dc;if(!stretch || alpha || (transparent && dc.stretch_mode<3))target_dc.stretch_mode=3;
                    GuiRect source_rect=*source;bool valid=true;
                    if(reads_source){const auto transform=gui_device_transform(gui_.contexts.at(arg(5)));if(transform[1]!=0 || transform[2]!=0){last_error_=87;valid=false;}
                        else {const auto a=gui_integer_point(transform,source_rect[0],source_rect[1]),b=gui_integer_point(transform,source_rect[2],source_rect[3]);if(!a || !b){last_error_=87;valid=false;}else source_rect={(*a)[0],(*a)[1],(*b)[0],(*b)[1]};}}
                    if(valid && alpha){
                        const auto& r=source_rect;
                        if(r[0]<0 || r[1]<0 || r[2]<r[0] || r[3]<r[1] || static_cast<unsigned>(r[2])>src->width() || static_cast<unsigned>(r[3])>src->height()){
                            last_error_=87;valid=false;
                        }else if(arg(0)==arg(5)){
                            const auto transform=gui_device_transform(dc);
                            const auto a=gui_integer_point(transform,(*destination)[0],(*destination)[1]),b=gui_integer_point(transform,(*destination)[2],(*destination)[3]);
                            if(!a || !b || (std::min((*a)[0],(*b)[0])<r[2] && std::max((*a)[0],(*b)[0])>r[0] &&
                                            std::min((*a)[1],(*b)[1])<r[3] && std::max((*a)[1],(*b)[1])>r[1])){
                                last_error_=87;valid=false;
                            }
                        }
                    }
                    if(valid && reads_source && !alpha && !transparent){
                        const auto& source_dc=gui_.contexts.at(arg(5));
                        const auto input=gui_.bitmaps.find(source_dc.bitmap),output=gui_.bitmaps.find(dc.bitmap);
                        const auto mono_ddb=[&](auto bitmap){
                            return bitmap!=gui_.bitmaps.end() && bitmap->second.bits_per_pixel==1 && !bitmap->second.dib_address;
                        };
                        const bool input_mono=mono_ddb(input),output_mono=mono_ddb(output);
                        if(input_mono && !output_mono){
                            const auto foreground=gui_resolve_color(gui_,dc,dc.color),background=gui_resolve_color(gui_,dc,dc.background);
                            if(foreground!=0 || background!=0xffffff)src=map_blit_colors(*src,0xffffff,background,foreground);
                        }else if(output_mono && !input_mono){
                            const auto specified=nt_bit?d(9):nt_stretch?d(11):UINT32_MAX;
                            auto key=gui_resolve_color(gui_,source_dc,specified==UINT32_MAX?source_dc.background:specified);
                            if(input!=gui_.bitmaps.end() && input->second.bits_per_pixel<=16){
                                const auto& bitmap=input->second;
                                const DibRowCodec codec(bitmap.bits_per_pixel,bitmap.dib_masks,bitmap.dib_palette);
                                std::array<std::uint8_t,2> encoded{};
                                if(codec.encode(std::span(&key,1),encoded,false))codec.decode(encoded,std::span(&key,1));
                            }
                            src=map_blit_colors(*src,key&0xffffffU,0xffffff,0);
                        }
                    }
                    if(valid){
                        if(trace_gdi_calls())std::fprintf(stderr,"[gdi-blit] unix=%.6f pid=%llu dst=%llx src=%llx size=%ux%u source=%d,%d,%d,%d clipped=%u clip=%d,%d,%d,%d excludes=%zu\n",trace_gdi_time(),static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(arg(0)),static_cast<unsigned long long>(pat?0:arg(5)),src?src->width():0,src?src->height():0,source_rect[0],source_rect[1],source_rect[2],source_rect[3],target_dc.clipped,target_dc.clip[0],target_dc.clip[1],target_dc.clip[2],target_dc.clip[3],target_dc.excluded.size());
                        transferred=blit_raster(memory,arg(0),src.get(),*destination,source_rect,target_dc,alpha?mode:UINT32_MAX,options,pattern.get());
                    }
                }
            }
            return transferred;
        };
        if(!poly)result=transfer(si(1),si(2),si(3),si(4),dc.brush);
        else if(!known_dc)last_error_=6;
        else if(reads_source)last_error_=87;
        else {
            // 四個 LONG 後接 HBRUSH。先讀完整輸入，以支援陣列本身位於目的 DIB 的情況。
            struct PatternRect {std::int32_t x,y,width,height;std::uint64_t brush;};
            const std::uint32_t count=d(3);
            const unsigned stride=x86_?20:24;
            const auto base=arg(2);
            std::vector<PatternRect> rectangles;
            if(count){
                memory.check(GuestAddress{base},std::size_t(count)*stride,Access::Read);
                rectangles.reserve(count);
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=base+std::uint64_t(i)*stride;
                    const auto coordinate=[&](unsigned offset){
                        return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{at+offset},32)));
                    };
                    rectangles.push_back({coordinate(0),coordinate(4),coordinate(8),coordinate(12),
                                          memory.load(GuestAddress{at+16},x86_?32:64)});
                }
            }
            result=1;
            for(const auto& rect:rectangles){
                if(!known_gdi_brush(gui_,rect.brush))continue;
                if(!transfer(rect.x,rect.y,rect.width,rect.height,rect.brush))result=0;
            }
        }
    }
    else if(symbol=="FillRect" || symbol=="FrameRect" || symbol=="InvertRect" || symbol=="DrawFocusRect" || symbol=="DrawEdge" || symbol=="DrawFrameControl"){
        if(!known_dc)last_error_=6;else if(!arg(1))last_error_=87;
        else if((symbol=="DrawFocusRect" || symbol=="DrawFrameControl") && dc.map_mode!=1)last_error_=50;
        else {
            GuiRect rect{};for(unsigned i=0;i<4;++i)rect[i]=static_cast<std::int32_t>(memory.load(GuestAddress{arg(1)+i*4},32));const auto width=static_cast<std::int64_t>(rect[2])-rect[0],height=static_cast<std::int64_t>(rect[3])-rect[1];const auto draw_bounds=rect;
            if(width<=0 || height<=0)result=1;
            else if(width>16384 || height>16384 || rect[0]<INT32_MIN+32768 || rect[1]<INT32_MIN+32768 || rect[2]>INT32_MAX-32768 || rect[3]>INT32_MAX-32768)last_error_=87;
            else {
                std::vector<GuiDraw> draws;std::uint32_t error=0;bool adjust=false;
                const auto box=[&](int left,int top,int right,int bottom,const GuiDraw& style){if(right<=left || bottom<=top)return;auto draw=style;draw.x=left;draw.y=top;draw.right=right;draw.bottom=bottom;draws.push_back(std::move(draw));};
                if(symbol=="DrawEdge"){error=gui_draw_edge(rect,d(2),d(3),draws);adjust=d(3)&0x2000;}
                else if(symbol=="DrawFrameControl"){
                    if(d(2)==4 && (d(3)&0x41f)==0x410 && width*height>65536)error=8;
                    else error=gui_frame_control(rect,d(2),d(3),draws);adjust=d(2)==4 && (d(3)&31)==16 && (d(3)&0x2000);
                }else {
                    GuiDraw style;style.kind=GuiDraw::Kind::Fill;
                    if(symbol=="FillRect" || symbol=="FrameRect"){
                        auto brush=arg(2);
                        if(symbol=="FillRect" && brush>=1 && brush<=gui_system_color_count)
                            brush=gui_system_paint_object(gui_,static_cast<unsigned>(brush-1),false);
                        if(brush==0xb005){result=1;arg.return_to(state,result);return std::nullopt;}
                        if(!gui_.brushes.contains(brush) && !(brush>=0xb000 && brush<=0xb004) && brush!=0xb012)error=6;
                        else {constexpr std::array<unsigned,5> stocks{0xffffff,0xc0c0c0,0x808080,0x404040,0};style.color=brush==0xb012?dc.dc_brush_color:gui_.brushes.contains(brush)?gui_.brushes.at(brush):stocks[brush-0xb000];style.hatch=gui_.brush_hatches.contains(brush)?gui_.brush_hatches.at(brush):-1;style.pattern_background=dc.background;style.pattern_opaque=dc.mode==2;style.brush_origin=dc.brush_origin;style.pattern_color=dc.color;if(const auto* pattern=gui_.brush_pattern(brush)){style.pattern_brush=brush;style.pattern_monochrome=pattern->bits_per_pixel==1;}}
                    }else {style.rop2=symbol=="InvertRect"?6:7;style.color=0xffffff;}
                    if(!error){
                        if(symbol=="FrameRect"){box(rect[0],rect[1],rect[2],rect[1]+1,style);if(height>1)box(rect[0],rect[3]-1,rect[2],rect[3],style);box(rect[0],rect[1]+1,rect[0]+1,rect[3]-1,style);if(width>1)box(rect[2]-1,rect[1]+1,rect[2],rect[3]-1,style);}
                        else if(symbol=="DrawFocusRect"){
                            for(int x=rect[0];x<rect[2];++x){if(((x^rect[1])&1)==0)box(x,rect[1],x+1,rect[1]+1,style);if(height>1 && ((x^(rect[3]-1))&1)==0)box(x,rect[3]-1,x+1,rect[3],style);}
                            for(int y=rect[1]+1;y<rect[3]-1;++y){if(((rect[0]^y)&1)==0)box(rect[0],y,rect[0]+1,y+1,style);if(width>1 && (((rect[2]-1)^y)&1)==0)box(rect[2]-1,y,rect[2],y+1,style);}
                        }else box(rect[0],rect[1],rect[2],rect[3],style);
                    }
                }
                if(error)last_error_=error;
                else {if(adjust)memory.check(GuestAddress{arg(1)},16,Access::Write);result=1;for(auto& draw:draws){draw.clipped=dc.clipped;draw.clip=dc.clip;draw.excluded=dc.excluded;if(symbol=="DrawFrameControl")logical_clip(draw,dc,draw_bounds);if(!raster_draw(memory,arg(0),draw)){if(draw.pattern_brush || window==gui_.windows.end()){last_error_=50;result=0;break;}window->second.drawing.push_back(draw);}}if(result && adjust)for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(1)+i*4},32,static_cast<std::uint32_t>(rect[i]));if(result && window!=gui_.windows.end())present_gui(window->first);}
            }
        }
    }
    else if(symbol=="DrawIcon" || symbol=="DrawIconEx"){
        const bool ex=symbol=="DrawIconEx";result=draw_gui_icon(memory,arg(0),arg(3),si(1),si(2),ex?d(4):0,ex?d(5):0,ex?d(8):15,ex?arg(7):0,ex?d(6):0);
    }
    else if(symbol=="GetBkMode")result=dc.mode;
    else if(symbol=="GetBkColor")result=dc.background;
    else if(symbol=="GetTextColor")result=dc.color;
    else if(symbol=="GetTextAlign")result=dc.alignment;
    else if(symbol=="CreateDIBSection" || symbol=="NtGdiCreateDIBSection"){
        const bool native=symbol=="NtGdiCreateDIBSection";
        const auto info=arg(native?3:1),bits_out=arg(native?8:3),section=arg(native?1:4);
        const auto usage=d(native?4:2),offset=d(native?2:5);
        const auto supplied=native?d(5):0U;
        // ppvBits 可為 NULL（不回傳位元指標，點陣圖照常建立）。
        {
            if(bits_out)memory.store(GuestAddress{bits_out},x86_?32:64,0);
            if(!info || usage>1 || (arg(0) && !known_dc) || (supplied && supplied<4)){last_error_=87;}
            else {
                const auto field=[&](unsigned offset,std::uint8_t bits=32){return static_cast<std::uint32_t>(memory.load(GuestAddress{info+offset},bits));};
                const auto header=field(0);
                const bool core=header==12;
                if((!core && header<40) || (supplied && supplied<header)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
                memory.check(GuestAddress{info},core?12:40,Access::Read);
                const auto width=core?static_cast<int>(field(4,16)):std::bit_cast<std::int32_t>(field(4));
                const auto height=core?static_cast<int>(field(6,16)):std::bit_cast<std::int32_t>(field(8));
                const auto planes=field(core?8:12,16),bpp=field(core?10:14,16);
                const auto compression=core?0U:field(16),used=core?0U:field(32);
                std::array<std::uint32_t,4> masks=bpp==16?std::array<std::uint32_t,4>{0x7c00,0x3e0,0x1f,0}:std::array<std::uint32_t,4>{0xff0000,0xff00,0xff,bpp==32?0xff000000U:0U};
                const bool supported=(core || header==40 || header==52 || header==56 || header==108 || header==124) && (bpp==1 || bpp==4 || bpp==8 || bpp==16 || bpp==24 || bpp==32) && (compression==0 || (compression==3 && (bpp==16 || bpp==32)));
                if(compression==3 && supplied && supplied<52){last_error_=87;arg.return_to(state,0);return std::nullopt;}
                if(supported){memory.check(GuestAddress{info},header,Access::Read);if(compression==3){for(unsigned i=0;i<3;++i)masks[i]=field(40+i*4);masks[3]=header>=56?field(52):0;}}
                if(!supported)last_error_=50;
                else if(bpp>8 && !valid_dib_masks(masks,bpp))last_error_=87;
                else if(width<=0 || !height || height==INT32_MIN || planes!=1)last_error_=87;
                else {
                    const auto rows=static_cast<std::uint32_t>(height<0?-height:height),columns=static_cast<std::uint32_t>(width);
                    if(columns>16384 || rows>16384 || std::uint64_t{columns}*rows>64*1024*1024)last_error_=8;
                    else if(bpp<=8 && used>(1U<<bpp))last_error_=87;
                    else {
                        std::vector<std::uint32_t> palette;
                        if(bpp<=8){const auto count=used?used:1U<<bpp;palette.reserve(count);
                            const auto logical=gui_palette_entries(gui_,gui_.contexts.contains(arg(0))?gui_.contexts.at(arg(0)).palette:0xb00f);
                            const unsigned entry_size=usage?2:core?3:4;
                            if(supplied && (supplied-header)/entry_size<count){last_error_=87;arg.return_to(state,0);return std::nullopt;}
                            memory.check(GuestAddress{info+header},static_cast<std::size_t>(count)*entry_size,Access::Read);
                            for(unsigned i=0;i<count;++i){if(usage){const auto index=field(header+i*2,16);palette.push_back(index<logical.size()?gui_palette_color(logical[index]):0);}
                                else {
                                    const auto at=header+i*entry_size;
                                    palette.push_back(field(at+2,8)|(field(at+1,8)<<8)|(field(at,8)<<16));
                                }}
                        }
                        result=create_dib_bitmap(memory,state,columns,height,static_cast<std::uint16_t>(bpp),section,offset);
                        if(result){
                            auto& bitmap=gui_.bitmaps.at(result);
                            bitmap.dib_compression=compression;
                            bitmap.dib_masks=masks;
                            bitmap.dib_palette=std::move(palette);
                            try{
                                import_dib_bitmap(memory,result);
                                if(native && arg(7))icm_profiles().bitmap_color_spaces.emplace(result,arg(7));
                                if(bits_out)memory.store(GuestAddress{bits_out},x86_?32:64,bitmap.dib_address);
                            }catch(...){
                                if(icm_profiles_)icm_profiles_->bitmap_color_spaces.erase(result);
                                if(bitmap.dib_view)(void)unmap_file_view(memory,bitmap.dib_view,true);
                                else (void)free_heap(memory,bitmap.dib_address,state);
                                gui_.bitmaps.erase(result);
                                throw;
                            }
                        }
                    }
                }
            }
        }
    }
    else if(symbol=="CreateBitmap"){
        const bool native=service.symbol=="NtGdiCreateBitmap";
        const bool empty=!d(0) || !d(1);
        const auto width=empty?1U:d(0),height=empty?1U:d(1);
        const auto requested=empty?1U:std::uint64_t{d(2)}*d(3);
        constexpr std::array<std::uint16_t,6> depths{1,4,8,16,24,32};
        const auto depth=std::lower_bound(depths.begin(),depths.end(),requested);
        const auto stride=depth==depths.end()?0:((std::uint64_t{width} * (*depth)+15)/16)*2;
        if(si(0)<0 || si(1)<0){
            if(!native || !arg(4))last_error_=87;
        }else if((empty && native) || depth==depths.end() || (!empty && (d(2)>32 || d(3)>32)) ||
                 width>=0x08000000 || stride*height>UINT32_MAX)last_error_=87;
        else {
            const auto bytes=static_cast<std::size_t>(stride*height);
            if(arg(4) && !empty)memory.check(GuestAddress{arg(4)},bytes,Access::Read);
            if(!gdi_bitmap_dimensions_fit(width,height)){
                last_error_=8;arg.return_to(state,0);return std::nullopt;
            }
            auto bitmap=gdi_ddb(width,height,*depth);
            if(arg(4) && !empty){
                dib_scratch_.resize(bytes);
                memory.read(GuestAddress{arg(4)},dib_scratch_);
                const DibRowCodec codec(*depth,bitmap.dib_masks,bitmap.dib_palette);
                for(unsigned y=0;y<height;++y){
                    const auto source=std::span(dib_scratch_).subspan(static_cast<std::size_t>(y)*stride,stride);
                    const auto pixels=std::span(bitmap.pixels).subspan(static_cast<std::size_t>(y)*width,width);
                    if(!codec.decode(source,pixels))throw HostCallFault("DDB 掃描列長度不符");
                }
            }
            gui_.bitmaps.emplace(gui_.next_object,std::move(bitmap));
            result=gui_.next_object++;
        }
    }
    else if(symbol=="TranslateCharsetInfo"){
        // CHARSETINFO{ciCharset, ciACP, FONTSIGNATURE}：TCI_SRCCHARSET(1) 以字元集值、TCI_SRCCODEPAGE(2) 以碼頁值、
        // TCI_SRCFONTSIG(3) 以指向 fsCsb[0] 的指標查表（取最低的已設位元）。UTF-8 ACP 沒有字元集，沿用 ANSI 並回報 65001。
        struct Entry {std::uint8_t charset;std::uint16_t page;std::uint32_t csb;};
        static constexpr Entry table[]{{0,1252,0x1},{238,1250,0x2},{204,1251,0x4},{161,1253,0x8},{162,1254,0x10},{177,1255,0x20},{178,1256,0x40},
            {186,1257,0x80},{163,1258,0x100},{222,874,0x10000},{128,932,0x20000},{134,936,0x40000},{129,949,0x80000},{136,950,0x100000},
            {130,1361,0x200000},{2,42,0x80000000U}};
        const auto mode=d(2);const Entry* found=nullptr;
        if(mode==1 || mode==2){
            const auto input=d(0);
            if(mode==2 && input==65001)found=&table[0];
            else for(const auto& entry:table)if(mode==1?entry.charset==input:entry.page==input){found=&entry;break;}
        }else if(mode==3 && arg(0)){
            const auto mask=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));
            for(const auto& entry:table)if(mask&entry.csb){found=&entry;break;}
        }
        if(!found || !arg(1))last_error_=87;
        else {
            std::array<std::uint8_t,32> info{};info[0]=found->charset;
            const std::uint32_t page=mode==2 && d(0)==65001?65001U:found->page;
            for(unsigned i=0;i<4;++i){info[4+i]=static_cast<std::uint8_t>(page>>(8*i));info[24+i]=static_cast<std::uint8_t>(found->csb>>(8*i));}
            memory.write(GuestAddress{arg(1)},info);result=1;
        }
    }else if(native_open || symbol=="CreateDCA" || symbol=="CreateDCW" || symbol=="CreateICA" || symbol=="CreateICW"){
        const auto fail=[&](std::uint32_t error){last_error_=error;arg.return_to(state,0);return std::optional<std::uint32_t>{};};
        const auto fold=[](std::u16string value){for(auto& c:value)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);return value;};
        const auto text=[&](std::uint64_t pointer){return pointer?fold(symbol.ends_with('W')?read_utf16(memory,GuestAddress{pointer}):ansi_to_utf16(read_ansi(memory,pointer))):std::u16string{};};
        constexpr std::uint32_t direct=0,compatible=1,information=2;
        const unsigned unit=x86_?4U:8U;
        const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto counted=[&](std::uint64_t address){
            if(!address)return std::u16string{};
            const auto size=memory.load(GuestAddress{address},16),maximum=memory.load(GuestAddress{address+2},16);
            const auto buffer=memory.load(GuestAddress{address+unit},bits);
            if((size&1U) || size>maximum || (size && !buffer))throw std::invalid_argument("GDI 裝置名稱長度不合法");
            auto value=size?read_utf16_counted(memory,GuestAddress{buffer},size/2):std::u16string{};
            if(value.find(u'\0')!=value.npos)throw std::invalid_argument("GDI 裝置名稱含有內嵌終止字元");
            return value;
        };
        const auto mode=arg(native_open?1:3);
        const auto kind=native_open?d(3):symbol.starts_with("CreateIC")?information:direct;
        const auto driver=native_open?(d(4)?std::u16string{u"display"}:std::u16string{u"winspool"}):text(arg(0));
        std::u16string device,port;
        const auto pdev=native_open?arg(8):0;
        try{
            if(kind>information)return fail(87);
            device=native_open?fold(counted(arg(0))):text(arg(1));
            if(native_open)port=counted(arg(2));
            if(pdev)memory.check(GuestAddress{pdev},unit,Access::Write);
        }catch(const std::invalid_argument&){return fail(87);}
        // 印表機裝置只依裝置名稱辨識：GDI 忽略 lpszDriver（DEVNAMES 的驅動程式欄或舊式驅動程式名稱都可傳入），只有顯示器驅動程式名稱不算印表機。
        const bool display_driver=driver==u"display" || driver==u"\\\\.\\display1";
        if(device==u"win64 pdf" && !display_driver){
            if(kind==compatible)return fail(87);
            if(native_open && arg(7)){
                const auto address=arg(7);
                memory.check(GuestAddress{address},unit*6,Access::Read);
                const auto name=memory.load(GuestAddress{address+unit},bits);
                if(name && fold(read_utf16(memory,GuestAddress{name}))!=u"win64 pdf")return fail(1797);
            }
            if(native_open)result=create_printer_dc(memory,mode,true,kind==information,arg(6),port);
            else result=create_printer_dc(memory,mode,symbol.ends_with('W'),kind==information);
        }
        else if(driver.empty() && device.empty())last_error_=87;
        else if((driver.empty() || driver==u"display" || driver==u"\\\\.\\display1") &&
                (device.empty() || device==u"\\\\.\\display1" || (native_open && device==u"display"))){
            if(native_open && (arg(6) || arg(7)))return fail(87);
            if(native_open && mode){
                const auto size=memory.load(GuestAddress{mode+68},16);
                if(size<188 || memory.load(GuestAddress{mode+70},16))return fail(87);
                memory.check(GuestAddress{mode},size,Access::Read);
                GuestScratch scratch(*this,memory,state);
                const auto current=scratch.allocate(220);
                if(!current)return fail(8);
                memory.store(GuestAddress{current+68},16,220);
                if(!nested_service(state,memory,"user32.dll","EnumDisplaySettingsExW",{0,UINT32_MAX,current,0}))return fail(50);
                const auto fields=memory.load(GuestAddress{mode+72},32);
                if(fields&~UINT64_C(0x207c00a0))return fail(50);
                for(const auto [flag,offset,width]:std::array<std::array<unsigned,3>,8>{{
                    {0x20,76,64},{0x80,84,32},{0x20000000,88,32},{0x40000,168,32},
                    {0x80000,172,32},{0x100000,176,32},{0x200000,180,32},{0x400000,184,32}}}){
                    if(!(fields&flag))continue;
                    const auto value=memory.load(GuestAddress{mode+offset},static_cast<std::uint8_t>(width));
                    if(flag==0x400000 && value<=1)continue;
                    if(value!=memory.load(GuestAddress{current+offset},static_cast<std::uint8_t>(width)))return fail(50);
                }
            }
            const auto handle=gui_.next_object;
            auto& context=gui_.contexts.try_emplace(handle).first->second;
            context.display=kind!=compatible;
            context.information=kind==information;
            result=gui_.next_object++;
        }else last_error_=50;
        if(result && pdev)memory.store(GuestAddress{pdev},bits,0);
    }else if(symbol=="CreateCompatibleDC"){if(arg(0) && !known_dc)last_error_=6;else{result=gui_.next_object++;gui_.contexts[result]={};}}
    else if(symbol=="CreateCompatibleBitmap"){
        const bool native=service.symbol=="NtGdiCreateCompatibleBitmap";
        if(!d(1) || !d(2)){
            if(native)last_error_=87;
            else result=nested_service(state,memory,"gdi32.dll","CreateBitmap",{1,1,1,1,0});
        }else if(!known_dc && (arg(0) || native))last_error_=6;
        else if(si(1)<0 || si(2)<0)last_error_=87;
        else if(!gdi_bitmap_dimensions_fit(d(1),d(2)))last_error_=8;
        else {
            const auto selected=gui_.bitmaps.find(dc.bitmap);
            if(selected!=gui_.bitmaps.end() && selected->second.dib_address){
                const auto& model=selected->second;
                result=create_dib_bitmap(memory,state,d(1),si(2),model.bits_per_pixel);
                if(result){
                    try{
                        auto& bitmap=gui_.bitmaps.at(result);
                        bitmap.dib_masks=model.dib_masks;bitmap.dib_compression=model.dib_compression;
                        bitmap.dib_palette=model.dib_palette;
                        import_dib_bitmap(memory,result);
                    }catch(...){
                        (void)nested_service(state,memory,"gdi32.dll","DeleteObject",{result});
                        throw;
                    }
                }
            }else{
                // GetDC(NULL) 的螢幕 DC（0x10000000）也是顯示裝置；當成記憶體 DC 會建出單色點陣圖，
                // VCL 等以螢幕 DC 建暫存畫布再 StretchBlt 的圖片會被轉成黑白。
                const bool device=!arg(0) || arg(0)==0x10000000U || dc.display || is_printer_dc(arg(0)) || window!=gui_.windows.end();
                const auto depth=selected!=gui_.bitmaps.end()?selected->second.bits_per_pixel:device?32U:1U;
                auto bitmap=gdi_ddb(d(1),d(2),static_cast<std::uint16_t>(depth));
                if(selected!=gui_.bitmaps.end()){
                    bitmap.dib_masks=selected->second.dib_masks;bitmap.dib_palette=selected->second.dib_palette;
                }
                gui_.bitmaps.emplace(gui_.next_object,std::move(bitmap));
                result=gui_.next_object++;
            }
        }
    }else if(symbol=="DeleteDC"){
        delete_printer_dc(arg(0));discard_metafile_recorder(arg(0));result=erase_gui_dc(arg(0));gui_.dc_objects.erase(arg(0));gui_.saved_contexts.erase(arg(0));
        if(auto* objects=gdi_driver_surfaces(processes_))objects->temporary_information_dcs.erase(arg(0));}
    else if(symbol=="DeleteObject" && ((arg(0)>=0xb006 && arg(0)<=0xb008) || arg(0)==0xb013))result=1;
    else if(symbol=="DeleteObject" &&
            (arg(0)-gui_system_brush_base<=gui_system_color_count || arg(0)-gui_system_pen_base<gui_system_color_count)){
        result=gui_.brushes.contains(arg(0)) || gui_.pens.contains(arg(0));
    }else if(symbol=="DeleteObject"){
        if(delete_server_metafile(arg(0))){arg.return_to(state,1);return std::nullopt;}
        const auto bitmap=gui_.bitmaps.find(arg(0));
        const auto owned=gui_.brush_bitmap_handles.find(arg(0));
        const bool brush_owned=bitmap!=gui_.bitmaps.end() && gui_.brush_owns_bitmap(arg(0));
        const auto selected=[&](const GuiDc& context){return (owned!=gui_.brush_bitmap_handles.end() && context.bitmap==owned->second) || context.bitmap==arg(0) || context.font==arg(0) || context.pen==arg(0) || context.brush==arg(0) || context.palette==arg(0);};
        const bool in_use=std::any_of(gui_.contexts.begin(),gui_.contexts.end(),[&](const auto& entry){return selected(entry.second);}) || std::any_of(gui_.saved_contexts.begin(),gui_.saved_contexts.end(),[&](const auto& entry){return std::any_of(entry.second.begin(),entry.second.end(),selected);});
        const auto driver_surfaces=gdi_driver_surfaces(processes_);
        const bool driver_locked=driver_surfaces && driver_surfaces->bitmaps.contains(arg(0)) && driver_surfaces->bitmaps.at(arg(0)).locks;
        if(in_use || brush_owned || driver_locked || (driver_surfaces && driver_surfaces->holds_bitmap(arg(0)))){last_error_=170;}
        else {const auto pen=gui_.pen_definitions.find(arg(0));
            if(pen!=gui_.pen_definitions.end()){
                if(pen->second.pattern_brush && !nested_service(state,memory,"gdi32.dll","DeleteObject",{pen->second.pattern_brush})){arg.return_to(state,0);return std::nullopt;}
                gui_.pen_definitions.erase(pen);
            }
            rasters_.erase(arg(0));raster_shared_.erase(arg(0));gui_.pen_widths.erase(arg(0));
            gui_.brush_hatches.erase(arg(0));gui_.brush_pattern_descriptions.erase(arg(0));
            const auto pattern=gui_.brush_patterns.find(arg(0));
            if(pattern!=gui_.brush_patterns.end() || owned!=gui_.brush_bitmap_handles.end()){
                if(icm_profiles_){
                    auto& translated=icm_profiles_->brush_translations;
                    translated.erase(translated.lower_bound({arg(0),0}),translated.upper_bound({arg(0),UINT64_MAX}));
                }
                if(owned!=gui_.brush_bitmap_handles.end()){
                    const auto handle=owned->second;
                    gui_.brush_bitmap_handles.erase(owned);
                    (void)nested_service(state,memory,"gdi32.dll","DeleteObject",{handle});
                }else{
                    if(pattern->second.dib_address)(void)free_heap(memory,pattern->second.dib_address,state);
                    gui_.brush_patterns.erase(pattern);
                }
            }
            if(bitmap!=gui_.bitmaps.end() && icm_profiles_)icm_profiles_->bitmap_color_spaces.erase(arg(0));
            if(bitmap!=gui_.bitmaps.end() && bitmap->second.dib_address && !bitmap->second.dib_external){if(bitmap->second.dib_view)(void)unmap_file_view(memory,bitmap->second.dib_view,true);else (void)free_heap(memory,bitmap->second.dib_address,state);}
            if(driver_surfaces){
                driver_surfaces->bitmaps.erase(arg(0));
                driver_surfaces->palettes.erase(arg(0));
            }
            result=((gui_.font_natives.erase(arg(0)),gui_.fonts.erase(arg(0))) || gui_.bitmaps.erase(arg(0)) || gui_.brushes.erase(arg(0)) || gui_.pens.erase(arg(0)) || gui_.regions.erase(arg(0)) || gui_.palettes.erase(arg(0)))?1:0;
        }
    }
    else if(symbol=="SelectObject" || symbol.starts_with("NtGdiSelect")){
        const bool generic=symbol=="SelectObject";
        if(!known_dc)last_error_=6;
        else if((is_printer_dc(arg(0)) || dc.display || dc.information || window!=gui_.windows.end()) && (gui_.bitmaps.contains(arg(1)) || arg(1)==0xb015))last_error_=50;
        else if((generic || symbol=="NtGdiSelectBitmap") && (gui_.bitmaps.contains(arg(1)) || arg(1)==0xb015)){
            const auto* driver=gdi_driver_surfaces(processes_);
            if(arg(1)!=0xb015 && ((driver && driver->holds_bitmap(arg(1))) ||
                std::any_of(gui_.contexts.begin(),gui_.contexts.end(),[&](const auto& entry){return entry.first!=arg(0) && entry.second.bitmap==arg(1);})))last_error_=170;
            else {result=dc.bitmap?dc.bitmap:0xb015;dc.bitmap=arg(1);}
        }
        else if((generic || symbol=="NtGdiSelectFont") && (gui_.fonts.contains(arg(1)) || (arg(1)>=0xb00a && arg(1)<=0xb011 && arg(1)!=0xb00f))){result=dc.font;dc.font=arg(1);gui_.dc_objects[arg(0)]=arg(1);}
        else if((generic || symbol=="NtGdiSelectPen") && (gui_.pens.contains(arg(1)) || arg(1)==0xb013 || (arg(1)>=0xb006 && arg(1)<=0xb008))){result=dc.pen;dc.pen=arg(1);}
        else if((generic || symbol=="NtGdiSelectBrush") && (gui_.brushes.contains(arg(1)) || arg(1)==0xb012 || (arg(1)>=0xb000 && arg(1)<=0xb005))){result=dc.brush;dc.brush=arg(1);}
        else last_error_=6;
    }else if(symbol=="SetTextColor"){result=dc.color;dc.color=d(1);if(window!=gui_.windows.end())window->second.text_color=d(1);}
    else if(symbol=="SetBkColor"){result=dc.background;dc.background=d(1);}
    else if(symbol=="SetBkMode"){result=dc.mode;if(d(1)==1 || d(1)==2)dc.mode=d(1);else result=0;if(window!=gui_.windows.end())window->second.background_mode=dc.mode;}
    else if(symbol=="SetTextAlign"){result=dc.alignment;dc.alignment=d(1);}
    else if(symbol=="GetPixel" || symbol=="SetPixel"){
        const auto bitmap=gui_.bitmaps.find(dc.bitmap);result=UINT32_MAX;const auto pixel_color=symbol=="SetPixel"?gui_resolve_color(gui_,dc,d(3)):0;
        auto device_color=pixel_color;
        if(symbol=="SetPixel" && dc.icm_mode==2 && icm_profiles_){
            if(const auto mapping=icm_profiles_->drawing_mapping(arg(0));mapping && !mapping->convert(std::span(&device_color,1))){
                last_error_=icm_error_invalid_cmm;arg.return_to(state,result);return std::nullopt;
            }
        }
        const auto point=gui_integer_point(gui_device_transform(dc),si(1),si(2));if(!point){last_error_=87;arg.return_to(state,result);return std::nullopt;}const auto px=(*point)[0],py=(*point)[1];const bool clipped=(dc.clipped && (px<dc.clip[0] || px>=dc.clip[2] || py<dc.clip[1] || py>=dc.clip[3])) || std::any_of(dc.excluded.begin(),dc.excluded.end(),[&](const auto& r){return px>=r[0] && px<r[2] && py>=r[1] && py<r[3];});
        if(clipped){arg.return_to(state,result);return std::nullopt;}
        if(const auto surface=raster_surface(memory,arg(0),symbol=="SetPixel");surface && px>=0 && py>=0 && static_cast<unsigned>(px)<surface->width() && static_cast<unsigned>(py)<surface->height()){
            if(symbol=="SetPixel"){
                GuiDraw draw;draw.kind=GuiDraw::Kind::Fill;draw.x=px;draw.y=py;draw.right=draw.x+1;draw.bottom=draw.y+1;draw.color=pixel_color;draw.clipped=dc.clipped;draw.clip=dc.clip;draw.excluded=dc.excluded;surface->draw(draw);
                // 原生 raster 是 BGRA8 UNORM，已解析的 RGB 可精確表示。
                // 無須為回傳同一顏色而逐點等待 GPU；GetPixel／GdiFlush 仍保留讀回屏障。
                static const bool readback=[] {const auto v=std::getenv("X64ARM_GDI_PIXEL_READBACK");return v && std::string_view(v)=="1";}();
                result=readback?surface->pixel(static_cast<unsigned>(px),static_cast<unsigned>(py)):device_color;
            }else result=surface->pixel(static_cast<unsigned>(px),static_cast<unsigned>(py));
        }else if(window!=gui_.windows.end() && !window->second.layered_pixels.empty() && px>=0 && py>=0 && static_cast<unsigned>(px)<window->second.width && static_cast<unsigned>(py)<window->second.height && static_cast<unsigned>(px)<window->second.layered_stride && static_cast<unsigned>(py)<window->second.layered_pixels.size()/window->second.layered_stride){auto& pixel=window->second.layered_pixels[static_cast<std::size_t>(py)*window->second.layered_stride+static_cast<unsigned>(px)];if(symbol=="SetPixel")pixel=0xff000000U|device_color;result=pixel&0xffffffU;
        }else if(bitmap!=gui_.bitmaps.end() && px>=0 && py>=0 && static_cast<unsigned>(px)<bitmap->second.width && static_cast<unsigned>(py)<bitmap->second.height){auto& pixel=bitmap->second.pixels[static_cast<std::size_t>(py)*bitmap->second.width+static_cast<unsigned>(px)];if(symbol=="SetPixel"){pixel=device_color;export_dib_bitmap(memory,dc.bitmap);}result=pixel&0xffffff;}
    }else if(symbol.starts_with("ExtTextOut") || symbol.starts_with("TextOut")){
        const bool ext=symbol.starts_with("Ext"),wide=symbol.ends_with('W');const auto count=d(ext?6:4),options=ext?d(3):0;
        const auto fail_text=[&](unsigned error){last_error_=error;arg.return_to(state,0);return std::optional<std::uint32_t>{};};
        if(!known_dc)return fail_text(6);
        if(count>(native_text?65535U:ext?8192U:65536U) || (options&~0x3c96U))return fail_text(87);
        if(native_text && arg(4))memory.check(GuestAddress{arg(4)},16,Access::Read);
        // Microsoft 的 A 版契約：GLYPH_INDEX 成功但不繪圖，也不錄入 EMF。
        if(!wide && (options&16U)){arg.return_to(state,1);return std::nullopt;}
        try {
        GuiDraw draw;draw.kind=GuiDraw::Kind::Text;draw.x=(dc.alignment&1)?dc.x:si(1);draw.y=(dc.alignment&1)?dc.y:si(2);draw.color=gui_resolve_color(gui_,dc,dc.color);const auto pointer=arg(ext?5:3);
        draw.glyph_indices=(options&16U)!=0;draw.rtl_reading=!draw.glyph_indices && ((options&128U) || (dc.alignment&256U));
        if(count && !pointer)return fail_text(87);memory.check(GuestAddress{pointer},count*(wide?2U:1U),Access::Read);
        std::string narrow;
        if(wide)for(std::uint64_t i=0;i<count;++i)draw.text.push_back(static_cast<char16_t>(memory.load(GuestAddress{pointer+i*2},16)));
        std::vector<std::uint8_t> narrow_sizes;
        draw.font=gui_font(gui_,dc.font);
        if(!wide){narrow.resize(count);for(std::uint64_t i=0;i<count;++i)narrow[static_cast<std::size_t>(i)]=static_cast<char>(memory.load(GuestAddress{pointer+i},8));draw.text=gdi_decode_ansi_text(narrow,draw.font.charset,&narrow_sizes);}
        const auto metrics=native_gui_?native_gui_->font_metrics(draw.font).value_or(fallback_font_metrics(draw.font)):fallback_font_metrics(draw.font);
        if(metrics.fixed_pitch && !draw.glyph_indices)draw.cell_width=static_cast<std::uint32_t>(metrics.average_width);
        const auto checked=[](std::int64_t value){if(value<INT32_MIN || value>INT32_MAX)throw std::invalid_argument("GDI 文字座標溢位");return static_cast<std::int32_t>(value);};
        if(ext && arg(7)){
            const bool pdy=(options&8192U)!=0;const auto stride=pdy?8U:4U;memory.check(GuestAddress{arg(7)},static_cast<std::size_t>(count)*stride,Access::Read);
            const auto advance=[&](unsigned i,unsigned axis){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(7)+i*stride+axis*4},32)));};
            // ETO_PDY 使用字型向上的垂直軸，GuiDraw 的邏輯 Y 向下。
            if(wide)for(unsigned i=0;i<count;++i){draw.advances.push_back(advance(i,0));if(pdy)draw.advances_y.push_back(checked(-static_cast<std::int64_t>(advance(i,1))));}
            else {
                // 每個字元的位移為其來源位元組在 lpDx 的總和（UTF-8 多位元組或 DBCS 雙位元組）；代理字元對的第二單位為 0。
                unsigned at=0;
                for(const auto size:narrow_sizes){
                    std::int64_t x=0,y=0;for(unsigned i=at;i<at+size && i<count;++i){x+=advance(i,0);if(pdy)y+=advance(i,1);}at+=size;
                    draw.advances.push_back(checked(x));if(pdy){checked(y);draw.advances_y.push_back(checked(-y));}
                }
            }
        }
        // 數字替換在繪圖／記錄前完成。保留每個原始碼點的總字距，包含代理對與 ETO_PDY。
        if(!draw.glyph_indices && !(options&0x1000U) && (options&0xc00U)){
            std::array<std::u16string,10> digits;
            for(unsigned i=0;i<10;++i)digits[i]=static_cast<char16_t>(u'0'+i);
            if(!(options&0x800U)){
                const auto thread=threads_.items.find(threads_.current);
                const auto locale=thread!=threads_.items.end() && thread->second.locale?thread->second.locale:0x409U;
                GuestScratch scratch(*this,memory,state);const auto buffer=scratch.allocate(42);if(!buffer)return fail_text(8);
                const auto units=nested_service(state,memory,"kernel32.dll","GetLocaleInfoW",{locale,0x13,buffer,21});
                if(!units)return fail_text(87);
                const auto local=read_utf16(memory,GuestAddress{buffer});
                std::size_t at=0;
                for(auto& digit:digits){
                    if(at>=local.size())return fail_text(13);
                    const auto start=at++;
                    if(U16_IS_LEAD(local[start]) && at<local.size() && U16_IS_TRAIL(local[at]))++at;
                    digit=local.substr(start,at-start);
                }
                if(at!=local.size())return fail_text(13);
            }
            std::u16string shaped;std::vector<std::int32_t> dx,dy;
            auto copy_advance=[&](const auto& source,auto& dest,std::size_t at,std::size_t from,std::size_t to){
                if(source.empty())return;
                if(from==to){dest.insert(dest.end(),source.data()+at,source.data()+at+from);return;}
                std::int64_t sum=source[at];if(from==2)sum+=source[at+1];
                dest.push_back(checked(sum));if(to==2)dest.push_back(0);
            };
            for(std::size_t at=0;at<draw.text.size();){
                UChar32 scalar=draw.text[at];std::size_t length=1;
                if(U16_IS_LEAD(draw.text[at]) && at+1<draw.text.size() && U16_IS_TRAIL(draw.text[at+1])){
                    scalar=U16_GET_SUPPLEMENTARY(draw.text[at],draw.text[at+1]);length=2;
                }
                const int decimal=u_charDigitValue(scalar);
                const auto replacement=decimal<0?std::u16string_view(draw.text).substr(at,length):
                    std::u16string_view(digits[static_cast<unsigned>(decimal)]);
                shaped+=replacement;
                copy_advance(draw.advances,dx,at,length,replacement.size());
                copy_advance(draw.advances_y,dy,at,length,replacement.size());
                at+=length;
            }
            draw.text=std::move(shaped);draw.advances=std::move(dx);draw.advances_y=std::move(dy);
        }
        if(draw.glyph_indices){const auto widths=native_gdi_glyph_advances(draw.font,draw.text);if(draw.advances.empty())draw.advances=widths;}
        if(!(ext && arg(7)) && (dc.char_extra || dc.break_count) && !draw.glyph_indices && !draw.text.empty()){
            // SetTextCharacterExtra／SetTextJustification：未給 lpDx 時，以字元自然寬度加上逐字間距作為位移（lpDx 優先，不再加間距）。
            const auto spacing=gui_text_spacing(dc,draw.text);
            std::vector<std::int32_t> cumulative;if(native_gui_)if(const auto native=native_gui_->text_advances(draw.font,draw.text))cumulative=*native;
            if(cumulative.size()!=draw.text.size()){cumulative.assign(draw.text.size(),0);std::int32_t extent=0;
                for(std::size_t i=0;i<draw.text.size();++i){extent+=native_gui_?native_gui_->text_width(draw.font,std::u16string(1,draw.text[i])).value_or(metrics.average_width):metrics.average_width;cumulative[i]=extent;}}
            std::int32_t previous=0;for(std::size_t i=0;i<cumulative.size();++i){draw.advances.push_back(checked(static_cast<std::int64_t>(cumulative[i])-previous+spacing[i]));previous=cumulative[i];}
        }
        const auto fallback_width=std::int64_t(draw.text.size())*metrics.average_width;
        std::int32_t text_width=0,text_height=0;if(draw.advances.empty()){const auto measured=native_gui_?native_gui_->text_width(draw.font,draw.text):std::nullopt;text_width=measured?*measured:checked(fallback_width);}
        else {std::int64_t x=0,y=0;for(std::size_t i=0;i<draw.advances.size();++i){x+=draw.advances[i];if(!draw.advances_y.empty())y+=draw.advances_y[i];checked(x);checked(y);}text_width=checked(x);text_height=checked(y);}
        const auto reference_x=draw.x,reference_y=draw.y;
        if((dc.alignment&6)==2){draw.x=checked(static_cast<std::int64_t>(draw.x)-text_width);draw.y=checked(static_cast<std::int64_t>(draw.y)-text_height);}
        else if((dc.alignment&6)==6){draw.x=checked(static_cast<std::int64_t>(draw.x)-text_width/2);draw.y=checked(static_cast<std::int64_t>(draw.y)-text_height/2);}
        if((dc.alignment&24)==24)draw.y=checked(static_cast<std::int64_t>(draw.y)-metrics.ascent);else if(dc.alignment&8)draw.y=checked(static_cast<std::int64_t>(draw.y)-metrics.height);
        checked(static_cast<std::int64_t>(draw.x)+text_width);checked(static_cast<std::int64_t>(draw.y)+metrics.height);
        const auto next_x=checked(static_cast<std::int64_t>(reference_x)+((dc.alignment&6)==6?0:(dc.alignment&2)?-static_cast<std::int64_t>(text_width):text_width));
        const auto next_y=checked(static_cast<std::int64_t>(reference_y)+((dc.alignment&6)==6?0:(dc.alignment&2)?-static_cast<std::int64_t>(text_height):text_height));
        draw.clipped=dc.clipped;draw.clip=dc.clip;draw.excluded=dc.excluded;draw.transform=gui_device_transform(dc);if(ext && (options&4) && arg(4)){GuiRect rect{};for(unsigned i=0;i<4;++i)rect[i]=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+i*4},32)));if(rect[0]>rect[2])std::swap(rect[0],rect[2]);if(rect[1]>rect[3])std::swap(rect[1],rect[3]);logical_clip(draw,dc,rect);}
        // ExtTextOut 的不透明／裁切矩形一律先正規化（Windows 於座標轉換後排序；點陣化以邏輯座標判定，軸對齊時覆蓋相同）。
        const auto rectangle=[&](GuiDraw& fill){
            fill.kind=GuiDraw::Kind::Fill;fill.color=gui_resolve_color(gui_,dc,dc.background);
            if(ext && (options&2) && arg(4)){
                std::int32_t* edges[]{&fill.x,&fill.y,&fill.right,&fill.bottom};
                for(unsigned i=0;i<4;++i)*edges[i]=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+i*4},32)));
                if(fill.x>fill.right)std::swap(fill.x,fill.right);
                if(fill.y>fill.bottom)std::swap(fill.y,fill.bottom);
            }else{
                fill.x=draw.x;fill.y=draw.y;fill.right=checked(static_cast<std::int64_t>(draw.x)+text_width);
                fill.bottom=checked(static_cast<std::int64_t>(draw.y)+metrics.height);
            }
        };
        if(const auto recorder=gui_.emf_recorders.find(arg(0));recorder!=gui_.emf_recorders.end()){
            // 一次文字輸出的背景與文字須一起成功，WMF 無法表示的字形或垂直位移不能留下背景。
            auto& meta=recorder->second;
            const auto size=meta.bytes.size(),draws=meta.draws.size();const auto records=meta.records;const auto bounds=meta.bounds;
            const auto rollback=[&]{meta.bytes.resize(size);meta.draws.resize(draws);meta.records=records;meta.bounds=bounds;};
            try{
                if(dc.mode==2 || (options&2)){
                    GuiDraw fill;rectangle(fill);fill.clipped=draw.clipped;fill.clip=draw.clip;fill.excluded=draw.excluded;fill.transform=draw.transform;
                    if(!record_metafile_draw(arg(0),fill)){rollback();return fail_text(50);}
                }
                if(!draw.text.empty() && !record_metafile_draw(arg(0),draw)){rollback();return fail_text(50);}
            }catch(...){rollback();throw;}
            result=1;
        }else if(const auto surface=raster_surface(memory,arg(0))){
            if(dc.mode==2 || (options&2)){GuiDraw fill;rectangle(fill);fill.clipped=draw.clipped;fill.clip=draw.clip;fill.excluded=draw.excluded;fill.transform=gui_device_transform(dc);surface->draw(fill);}
            if(!draw.text.empty()){draw.transform=gui_device_transform(dc);surface->draw(draw);}
            // 保留有界的文字診斷，畫面本身存在 GPU，不重播歷史圖元。
            if(window!=gui_.windows.end()){auto& history=window->second.drawing;if(history.size()>=256)history.erase(history.begin(),history.begin()+128);history.push_back(draw);if(native_gui_ && !draw.glyph_indices)native_gui_->graphics_text(window->first,draw);}result=1;
        }else if(window!=gui_.windows.end()){
            if(window->second.drawing.size()>65536)throw HostCallFault("GDI 繪圖命令超出上限");
            if(dc.mode==2 || (options&2)){GuiDraw fill;rectangle(fill);fill.clipped=draw.clipped;fill.clip=draw.clip;fill.excluded=draw.excluded;fill.transform=gui_device_transform(dc);window->second.drawing.push_back(fill);}
            if(!draw.text.empty())window->second.drawing.push_back(draw);present_gui(window->first);result=1;
        }else if(gui_.bitmaps.contains(dc.bitmap)){
            if(draw.glyph_indices || std::any_of(draw.text.begin(),draw.text.end(),[](char16_t c){return c!=u' ';}))return fail_text(50);
            auto& bitmap=gui_.bitmaps.at(dc.bitmap);GuiDraw fill;rectangle(fill);
            for(std::uint32_t y=0;y<bitmap.height;++y)for(std::uint32_t x=0;x<bitmap.width;++x)if(static_cast<std::int32_t>(x)>=fill.x && static_cast<std::int32_t>(x)<fill.right && static_cast<std::int32_t>(y)>=fill.y && static_cast<std::int32_t>(y)<fill.bottom){auto& pixel=bitmap.pixels[static_cast<std::size_t>(y)*bitmap.width+x];if(dc.mode==2 || (options&2))pixel=gui_resolve_color(gui_,dc,dc.background);if(draw.font.underline && static_cast<std::int32_t>(y)==draw.y+metrics.ascent+1)pixel=gui_resolve_color(gui_,dc,dc.color);}
            export_dib_bitmap(memory,dc.bitmap);result=1;
        }else last_error_=6;
        if(result && (dc.alignment&1)){dc.x=next_x;dc.y=next_y;}
        }catch(const std::bad_alloc&){return fail_text(8);}catch(const std::invalid_argument&){return fail_text(87);}catch(const std::domain_error&){return fail_text(50);}
    }
    else if(symbol=="MoveToEx"){if(arg(3)){memory.store(GuestAddress{arg(3)},32,static_cast<std::uint32_t>(dc.x));memory.store(GuestAddress{arg(3)+4},32,static_cast<std::uint32_t>(dc.y));}dc.x=si(1);dc.y=si(2);result=1;}
    else if(symbol=="Polyline"){
        const auto count=si(2);
        if(count<2 || count>65536)last_error_=87;
        else if(window==gui_.windows.end() && !raster_surface(memory,arg(0)))last_error_=dc.bitmap?50:6;
        else if(window!=gui_.windows.end() && !native_gui_ && window->second.drawing.size()+static_cast<std::size_t>(count-1)>65536)last_error_=8;
        else {
            memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(count)*8,Access::Read);
            const auto coordinate=[&](std::uint64_t offset){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+offset},32)));};
            // POINT 在 x64 仍由兩個 LONG 組成；Polyline 不讀取或改動 DC 的 current position。
            auto x=coordinate(0),y=coordinate(4);
            for(std::int32_t i=1;i<count;++i){const auto offset=static_cast<std::uint64_t>(i)*8;const auto next_x=coordinate(offset),next_y=coordinate(offset+4);
                if(dc.pen!=0xb008){GuiDraw draw;draw.kind=GuiDraw::Kind::Line;draw.rop2=dc.rop2;draw.x=x;draw.y=y;draw.right=next_x;draw.bottom=next_y;
                    draw.color=dc.pen==0xb013?dc.dc_pen_color:gui_.pens.contains(dc.pen)?gui_.pens.at(dc.pen):dc.pen==0xb006?0xffffff:0;
                    draw.clipped=dc.clipped;draw.clip=dc.clip;draw.excluded=dc.excluded;draw.pen_width=gui_.pen_widths.contains(dc.pen)?gui_.pen_widths.at(dc.pen):1;if(!raster_draw(memory,arg(0),draw))window->second.drawing.push_back(std::move(draw));}
                x=next_x;y=next_y;
            }
            if(window!=gui_.windows.end() && !native_gui_)present_gui(window->first);result=1;
        }
    }
    else if(symbol=="LineTo" || symbol=="Rectangle" || symbol=="Ellipse"){
        GuiDraw draw;draw.rop2=dc.rop2;draw.kind=symbol=="LineTo"?GuiDraw::Kind::Line:symbol=="Ellipse"?GuiDraw::Kind::Ellipse:GuiDraw::Kind::Rectangle;
        draw.clipped=dc.clipped;draw.clip=dc.clip;draw.excluded=dc.excluded;draw.color=dc.pen==0xb013?dc.dc_pen_color:gui_.pens.contains(dc.pen)?gui_.pens.at(dc.pen):dc.pen==0xb006?0xffffff:0;
        draw.pen_width=dc.pen==0xb008?0:gui_.pen_widths.contains(dc.pen)?gui_.pen_widths.at(dc.pen):1;
        draw.x=symbol=="LineTo"?dc.x:si(1);draw.y=symbol=="LineTo"?dc.y:si(2);draw.right=symbol=="LineTo"?si(1):si(3);draw.bottom=symbol=="LineTo"?si(2):si(4);
        draw.filled=symbol!="LineTo" && dc.brush!=0xb005;draw.fill_color=dc.brush==0xb012?dc.dc_brush_color:gui_.brushes.contains(dc.brush)?gui_.brushes.at(dc.brush):dc.brush==0xb000?0xffffff:dc.brush==0xb001?0xc0c0c0:dc.brush==0xb002?0x808080:dc.brush==0xb003?0x404040:0;
        draw.hatch=gui_.brush_hatches.contains(dc.brush)?gui_.brush_hatches.at(dc.brush):-1;draw.pattern_background=dc.background;draw.pattern_opaque=dc.mode==2;
        draw.brush_origin=dc.brush_origin;draw.pattern_color=dc.color;
        if(const auto* pattern=draw.filled?gui_.brush_pattern(dc.brush):nullptr){draw.pattern_brush=dc.brush;draw.pattern_monochrome=pattern->bits_per_pixel==1;}
        if(raster_draw(memory,arg(0),draw))result=1;
        else if(draw.pattern_brush)last_error_=50;
        else if(window!=gui_.windows.end()){
            if(draw.filled){auto fill=draw;fill.kind=GuiDraw::Kind::Fill;fill.color=draw.fill_color;window->second.drawing.push_back(fill);}if(draw.pen_width)window->second.drawing.push_back(draw);present_gui(window->first);result=1;
        }else last_error_=6;
        if(symbol=="LineTo"){dc.x=si(1);dc.y=si(2);}
    }
    else throw HostCallFault("尚未實作 GDI 服務");
    }catch(const HostCallFault&){
        if(symbol!="CreateDIBSection" && symbol!="NtGdiCreateDIBSection")throw;
        last_error_=87;result=0;
    }catch(const MemoryFault&){
        if(symbol=="CreateBitmap"){
            if(service.symbol!="NtGdiCreateBitmap")last_error_=998;
            arg.return_to(state,0);return std::nullopt;
        }
        if(!symbol.starts_with("ExtTextOut") && !symbol.starts_with("TextOut") &&
           symbol!="NtGdiHT_Get8BPPFormatPalette" && symbol!="NtGdiHT_Get8BPPMaskPalette" &&
           symbol!="NtGdiGetObjectBitmapHandle" && service.symbol!="NtGdiDoPalette" && symbol!="NtGdiCreatePaletteInternal" && symbol!="CreatePalette" &&
           symbol!="GetColorAdjustment" && symbol!="SetColorAdjustment" && symbol!="GetRasterizerCaps" &&
           symbol!="GetDeviceGammaRamp" && symbol!="SetDeviceGammaRamp" &&
           symbol!="PolyPatBlt" && symbol!="GradientFill" && symbol!="GdiGradientFill" && symbol!="NtGdiDrawStream" &&
           symbol!="NtGdiCreateDIBSection" && symbol!="CreateDIBSection" && symbol!="GetBitmapBits" && symbol!="SetBitmapBits" &&
           symbol!="SetBitmapDimensionEx" && symbol!="GetBitmapDimensionEx" && symbol!="SetBrushOrgEx" && symbol!="NtGdiOpenDCW")throw;
        last_error_=998;result=0;
    }catch(const std::bad_alloc&){last_error_=8;result=(symbol=="GetPixel" || symbol=="SetPixel")?UINT32_MAX:0;}
    if(trace_gdi_calls())std::fprintf(stderr,"[gdi-result] unix=%.6f pid=%llu thread=%llu action=%.*s result=%llx error=%u\n",trace_gdi_time(),static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(threads_.current),static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned long long>(result),last_error_);
    arg.return_to(state,result);return std::nullopt;
}
}
