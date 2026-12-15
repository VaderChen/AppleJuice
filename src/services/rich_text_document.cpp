// 豐富文字文件模型：編輯、格式、版面配置與點擊測試（RTF 讀寫在 rich_text_rtf.cpp）。
#include "x64arm/rich_text_document.hpp"
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <stdexcept>

namespace x64arm::richtext {
namespace {
constexpr char16_t cr=u'\r';
std::size_t count_breaks(std::u16string_view text){return static_cast<std::size_t>(std::count(text.begin(),text.end(),cr));}
}

void apply(CharFormat& t,const CharFormat& s,std::uint32_t mask){
    // CFM_BOLD…CFM_REVISED 與 CFM_SUBSCRIPT 直接對應效果位元；CFM_COLOR／CFM_BACKCOLOR 一併帶入自動色彩位元。
    std::uint32_t effects=mask&(cfm_effects|cfm_subscript);
    if(mask&cfm_color){effects|=cfe_autocolor;t.color=s.color;}
    if(mask&cfm_backcolor){effects|=cfe_autobackcolor;t.back=s.back;}
    t.effects=(t.effects&~effects)|(s.effects&effects);
    if((mask&cfm_subscript) && (s.effects&cfm_subscript)==cfm_subscript)t.effects&=~cfe_subscript; // 同時設定時以上標為準
    if(mask&cfm_weight){t.weight=s.weight?s.weight:400;t.effects=(t.effects&~cfe_bold)|(t.weight>=700?cfe_bold:0U);}
    if((mask&cfe_bold) && !(mask&cfm_weight))t.weight=(s.effects&cfe_bold)?700:400; // CFM_WEIGHT 較精確，優先
    if(mask&cfm_size)t.height=std::clamp<std::int32_t>(s.height,20,32767*20);
    if(mask&cfm_offset)t.offset=s.offset;
    if(mask&cfm_charset)t.charset=s.charset;
    if(mask&cfm_face){t.face=s.face.substr(0,31);t.pitch_family=s.pitch_family;}
    if(mask&cfm_spacing)t.spacing=s.spacing;
    if(mask&cfm_style)t.style=s.style;
    if(mask&cfm_kerning)t.kerning=s.kerning;
    if(mask&cfm_lcid)t.lcid=s.lcid;
    if(mask&cfm_underlinetype)t.underline_type=s.underline_type;
    if(mask&cfm_animation)t.animation=s.animation;
    if(mask&cfm_revauthor)t.rev_author=s.rev_author;
}
void apply(ParaFormat& t,const ParaFormat& s,std::uint32_t mask){
    if(mask&pfm_startindent)t.start_indent=s.start_indent;
    else if(mask&pfm_offsetindent)t.start_indent+=s.start_indent; // 絕對值優先；只有相對值時才累加
    if(mask&pfm_rightindent)t.right_indent=s.right_indent;
    if(mask&pfm_offset)t.offset=s.offset;
    if(mask&pfm_alignment)t.alignment=s.alignment;
    if(mask&pfm_tabstops){t.tabs=s.tabs;if(t.tabs.size()>32)t.tabs.resize(32);}
    if(mask&pfm_numbering)t.numbering=s.numbering;
    if(const auto e=static_cast<std::uint16_t>((mask&pfm_effects)>>16))t.effects=static_cast<std::uint16_t>((t.effects&~e)|(s.effects&e));
    if(mask&pfm_spacebefore)t.space_before=s.space_before;
    if(mask&pfm_spaceafter)t.space_after=s.space_after;
    if(mask&pfm_linespacing){t.line_spacing=s.line_spacing;t.line_rule=s.line_rule;}
    if(mask&pfm_style)t.style=s.style;
    if(mask&pfm_shading){t.shading_weight=s.shading_weight;t.shading_style=s.shading_style;}
    if(mask&pfm_border){t.border_space=s.border_space;t.border_width=s.border_width;t.borders=s.borders;}
    if(mask&pfm_numberingstyle)t.numbering_style=s.numbering_style;
    if(mask&pfm_numberingtab)t.numbering_tab=s.numbering_tab;
    if(mask&pfm_numberingstart)t.numbering_start=s.numbering_start;
    if(mask&pfm_outlinelevel)t.outline_level=s.outline_level;
}

Document::Document(){formats_.emplace_back();paragraphs_.emplace_back();}
void Document::clear(){text_.clear();runs_.clear();formats_.resize(1);paragraphs_.assign(1,default_paragraph_);}
std::size_t Document::paragraph_of(std::size_t position) const{
    position=std::min(position,text_.size());
    return count_breaks(std::u16string_view(text_).substr(0,position));
}
std::size_t Document::paragraph_start(std::size_t index) const{
    if(!index)return 0;std::size_t seen=0;
    for(std::size_t i=0;i<text_.size();++i)if(text_[i]==cr && ++seen==index)return i+1;
    return text_.size();
}
std::size_t Document::paragraph_end(std::size_t index) const{
    const auto at=text_.find(cr,paragraph_start(index));return at==std::u16string::npos?text_.size():at;
}
const CharFormat& Document::format_at(std::size_t position) const{
    if(position<runs_.size())return formats_[runs_[position]];
    return runs_.empty()?formats_.front():formats_[runs_.back()];
}
CharFormat Document::insertion_format(std::size_t position) const{
    position=std::min(position,text_.size());
    if(position && text_[position-1]!=cr)return format_at(position-1);
    if(position<text_.size())return format_at(position);
    return position?format_at(position-1):formats_.front();
}
std::uint32_t Document::intern(const CharFormat& format){
    for(std::size_t i=formats_.size();i-->0;)if(formats_[i]==format)return static_cast<std::uint32_t>(i);
    if(formats_.size()>=4096)compact();
    for(std::size_t i=formats_.size();i-->0;)if(formats_[i]==format)return static_cast<std::uint32_t>(i);
    if(formats_.size()>=65536)throw std::length_error("格式數量超過上限");
    formats_.push_back(format);return static_cast<std::uint32_t>(formats_.size()-1);
}
// 移除沒有字元使用的格式（索引 0 的預設格式保留）。
void Document::compact(){
    std::vector<std::uint32_t> remap(formats_.size(),UINT32_MAX);remap[0]=0;std::vector<CharFormat> kept{formats_[0]};
    for(auto& run:runs_){if(remap[run]==UINT32_MAX){remap[run]=static_cast<std::uint32_t>(kept.size());kept.push_back(formats_[run]);}run=remap[run];}
    formats_=std::move(kept);
}
void Document::replace(std::size_t first,std::size_t last,std::u16string_view inserted,const CharFormat& format){
    Fragment fragment;fragment.text=inserted;fragment.formats.assign(inserted.size(),format);
    const auto paragraph=paragraphs_.at(paragraph_of(std::min(first,text_.size())));
    fragment.paragraphs.assign(count_breaks(inserted)+1,paragraph);
    replace(first,last,fragment,false);
}
void Document::replace(std::size_t first,std::size_t last,const Fragment& fragment,bool whole){
    if(fragment.formats.size()!=fragment.text.size() || fragment.paragraphs.size()!=count_breaks(fragment.text)+1)
        throw std::invalid_argument("豐富文字片段不一致");
    if(whole){first=0;last=text_.size();}
    first=std::min(first,text_.size());last=std::clamp(last,first,text_.size());
    const auto paragraph=paragraph_of(first);
    const auto removed=count_breaks(std::u16string_view(text_).substr(first,last-first));
    // 被刪除的段落標記把段落合併；合併後的段落保留最後一個（仍存在的）段落標記的格式。
    paragraphs_.erase(paragraphs_.begin()+static_cast<std::ptrdiff_t>(paragraph),paragraphs_.begin()+static_cast<std::ptrdiff_t>(paragraph+removed));
    // 插入的段落標記結束的段落使用片段的段落格式；插入點之後的內容仍屬於原段落。
    const auto added=fragment.paragraphs.size()-1;
    paragraphs_.insert(paragraphs_.begin()+static_cast<std::ptrdiff_t>(paragraph),fragment.paragraphs.begin(),fragment.paragraphs.begin()+static_cast<std::ptrdiff_t>(added));
    if(whole)paragraphs_.back()=fragment.paragraphs.back();
    std::vector<std::uint32_t> runs;runs.reserve(fragment.formats.size());
    const CharFormat* previous=nullptr;std::uint32_t previous_index=0;
    for(const auto& f:fragment.formats){if(!previous || !(*previous==f)){previous_index=intern(f);previous=&f;}runs.push_back(previous_index);}
    text_.replace(first,last-first,fragment.text);
    runs_.erase(runs_.begin()+static_cast<std::ptrdiff_t>(first),runs_.begin()+static_cast<std::ptrdiff_t>(last));
    runs_.insert(runs_.begin()+static_cast<std::ptrdiff_t>(first),runs.begin(),runs.end());
}
Fragment Document::extract(std::size_t first,std::size_t last) const{
    first=std::min(first,text_.size());last=std::clamp(last,first,text_.size());
    Fragment out;out.text=text_.substr(first,last-first);out.formats.reserve(out.text.size());
    for(std::size_t i=first;i<last;++i)out.formats.push_back(formats_[runs_[i]]);
    const auto begin=paragraph_of(first);
    for(std::size_t i=0;i<=count_breaks(out.text);++i)out.paragraphs.push_back(paragraphs_.at(begin+i));
    out.last_paragraph_formatted=last==text_.size();
    return out;
}
void Document::set_default_format(const CharFormat& format,std::uint32_t mask){apply(formats_[0],format,mask);}
void Document::set_char_format(std::size_t first,std::size_t last,const CharFormat& format,std::uint32_t mask){
    first=std::min(first,text_.size());last=std::clamp(last,first,text_.size());
    std::map<std::uint32_t,std::uint32_t> changed;
    for(std::size_t i=first;i<last;++i){
        auto found=changed.find(runs_[i]);
        if(found==changed.end()){CharFormat f=formats_[runs_[i]];apply(f,format,mask);found=changed.emplace(runs_[i],intern(f)).first;}
        runs_[i]=found->second;
    }
}
namespace {
std::uint32_t char_differences(const CharFormat& a,const CharFormat& b){
    std::uint32_t m=0;const auto e=a.effects^b.effects;
    m|=e&(cfm_effects|cfm_subscript);
    if((e&cfe_autocolor) || (!(a.effects&cfe_autocolor) && a.color!=b.color))m|=cfm_color;
    if((e&cfe_autobackcolor) || (!(a.effects&cfe_autobackcolor) && a.back!=b.back))m|=cfm_backcolor;
    if(a.height!=b.height)m|=cfm_size;
    if(a.offset!=b.offset)m|=cfm_offset;
    if(a.charset!=b.charset)m|=cfm_charset;
    if(a.face!=b.face || a.pitch_family!=b.pitch_family)m|=cfm_face;
    if(a.weight!=b.weight)m|=cfm_weight;
    if(a.spacing!=b.spacing)m|=cfm_spacing;
    if(a.style!=b.style)m|=cfm_style;
    if(a.kerning!=b.kerning)m|=cfm_kerning;
    if(a.lcid!=b.lcid)m|=cfm_lcid;
    if(a.underline_type!=b.underline_type)m|=cfm_underlinetype;
    if(a.animation!=b.animation)m|=cfm_animation;
    if(a.rev_author!=b.rev_author)m|=cfm_revauthor;
    return m;
}
std::uint32_t para_differences(const ParaFormat& a,const ParaFormat& b){
    std::uint32_t m=0;
    if(a.start_indent!=b.start_indent)m|=pfm_startindent|pfm_offsetindent;
    if(a.right_indent!=b.right_indent)m|=pfm_rightindent;
    if(a.offset!=b.offset)m|=pfm_offset;
    if(a.alignment!=b.alignment)m|=pfm_alignment;
    if(a.tabs!=b.tabs)m|=pfm_tabstops;
    if(a.numbering!=b.numbering)m|=pfm_numbering;
    m|=static_cast<std::uint32_t>(a.effects^b.effects)<<16&pfm_effects;
    if(a.space_before!=b.space_before)m|=pfm_spacebefore;
    if(a.space_after!=b.space_after)m|=pfm_spaceafter;
    if(a.line_spacing!=b.line_spacing || a.line_rule!=b.line_rule)m|=pfm_linespacing;
    if(a.style!=b.style)m|=pfm_style;
    if(a.shading_weight!=b.shading_weight || a.shading_style!=b.shading_style)m|=pfm_shading;
    if(a.border_space!=b.border_space || a.border_width!=b.border_width || a.borders!=b.borders)m|=pfm_border;
    if(a.numbering_style!=b.numbering_style)m|=pfm_numberingstyle;
    if(a.numbering_tab!=b.numbering_tab)m|=pfm_numberingtab;
    if(a.numbering_start!=b.numbering_start)m|=pfm_numberingstart;
    return m;
}
}
std::uint32_t Document::char_format(std::size_t first,std::size_t last,CharFormat& out) const{
    first=std::min(first,text_.size());last=std::clamp(last,first,text_.size());
    if(first==last){out=insertion_format(first);return cfm_all2;}
    out=formats_[runs_[first]];std::uint32_t differ=0;std::uint32_t seen=runs_[first];
    for(std::size_t i=first+1;i<last;++i)if(runs_[i]!=seen){seen=runs_[i];differ|=char_differences(out,formats_[seen]);}
    return cfm_all2&~differ;
}
void Document::set_default_paragraph(const ParaFormat& format,std::uint32_t mask){apply(default_paragraph_,format,mask);}
namespace {
std::pair<std::size_t,std::size_t> paragraph_span(const Document& d,std::size_t first,std::size_t last){
    first=std::min(first,d.size());last=std::clamp(last,first,d.size());
    // 選取範圍結束於段落開頭時，該段落不算在內。
    const auto end=last>first && d.text()[last-1]==cr?d.paragraph_of(last-1):d.paragraph_of(last);
    return {d.paragraph_of(first),end};
}
}
void Document::set_para_format(std::size_t first,std::size_t last,const ParaFormat& format,std::uint32_t mask){
    const auto [begin,end]=paragraph_span(*this,first,last);
    for(auto i=begin;i<=end;++i)apply(paragraphs_.at(i),format,mask);
}
std::uint32_t Document::para_format(std::size_t first,std::size_t last,ParaFormat& out) const{
    const auto [begin,end]=paragraph_span(*this,first,last);
    out=paragraphs_.at(begin);std::uint32_t differ=0;
    for(auto i=begin+1;i<=end;++i)differ|=para_differences(out,paragraphs_.at(i));
    return pfm_all2&~differ;
}
bool Document::range_has(std::size_t first,std::size_t last,std::uint32_t effects) const{
    first=std::min(first,text_.size());last=std::clamp(last,first,text_.size());
    for(std::size_t i=first;i<last;++i)if(formats_[runs_[i]].effects&effects)return true;
    return false;
}

std::u16string normalize_input(std::u16string_view text,bool multiline){
    std::u16string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();++i){
        auto c=text[i];
        if(c==cr){
            if(i+2<text.size() && text[i+1]==cr && text[i+2]==u'\n')i+=2;    // EM_FMTLINES 的軟換行
            else if(i+1<text.size() && text[i+1]==u'\n')++i;
        }else if(c==u'\n')c=cr;
        if(c==cr && !multiline)break;
        out.push_back(c);
    }
    return out;
}
std::u16string text_range(const Document& d,std::size_t first,std::size_t last,bool crlf){
    first=std::min(first,d.size());last=std::clamp(last,first,d.size());
    std::u16string out;out.reserve(last-first);
    for(auto i=first;i<last;++i){out.push_back(d.text()[i]);if(crlf && d.text()[i]==cr)out.push_back(u'\n');}
    return out;
}

std::int32_t twips_to_pixels(std::int32_t twips,std::int32_t dpi) noexcept{
    const auto v=static_cast<std::int64_t>(twips)*dpi;return static_cast<std::int32_t>(v>=0?(v+720)/1440:-((-v+720)/1440));
}
namespace {
bool cjk(char16_t c) noexcept{return (c>=0x2e80 && c<=0x9fff) || (c>=0xac00 && c<=0xd7af) || (c>=0xf900 && c<=0xfaff) || (c>=0xff00 && c<=0xffef);}
bool break_after(char16_t c) noexcept{return c==u' ' || c==u'\t' || c==u'-' || c==0x200b || cjk(c);}
}
Layout layout(const Document& d,const Measure& measure,std::int32_t view,bool wrap,char16_t password){
    Layout out;out.view=std::max(view,0);out.wrap=wrap && out.view>0;const auto& text=d.text();const auto size=text.size();
    out.x.assign(size+1,0);out.advance.assign(size,0);
    // 量測每個字元的前進寬度：依格式分段（CR 與定位字元各自成段），隱藏文字寬度為 0。
    std::vector<FontMetrics> metrics(size+1);
    for(std::size_t i=0;i<size;){
        auto j=i+1;const bool special=text[i]==cr || text[i]==u'\t';
        if(!special)while(j<size && text[j]!=cr && text[j]!=u'\t' && d.format_id(j)==d.format_id(i))++j;
        const auto& f=d.format_at(i);const auto m=measure.metrics(f);
        for(auto k=i;k<j;++k)metrics[k]=m;
        if(!special && !(f.effects&cfe_hidden)){
            std::u16string run=password?std::u16string(j-i,password):std::u16string(text.substr(i,j-i));
            if(f.effects&(cfe_allcaps|cfe_smallcaps))for(auto& c:run)c=unicode_case_unit(c,true); // 與繪製相同的大小寫轉換
            const auto widths=measure.advances(f,run);
            for(auto k=i;k<j;++k)out.advance[k]=k-i<widths.size()?std::max(widths[k-i],0):0;
        }
        i=j;
    }
    metrics[size]=measure.metrics(d.insertion_format(size));
    std::size_t paragraph=0,start=0;std::int32_t top=0;
    for(;;){
        const auto end=std::min(text.find(cr,start),size);
        const auto& p=d.paragraph(paragraph);
        const auto indent=twips_to_pixels(p.start_indent,measure.dpi),offset=twips_to_pixels(p.offset,measure.dpi),right=twips_to_pixels(p.right_indent,measure.dpi);
        const auto tab_stop=[&](std::int32_t x){
            for(const auto t:p.tabs){const auto at=twips_to_pixels(t&0xffffff,measure.dpi);if(at>x)return at;}
            const auto step=std::max(1,twips_to_pixels(720,measure.dpi));return (x/step+1)*step;
        };
        top+=twips_to_pixels(p.space_before,measure.dpi);
        std::size_t line_start=start;bool first_line=true;
        do{
            const auto left=std::max(0,first_line?indent:indent+offset);
            const auto limit=std::max(1,out.view-left-right);
            std::int32_t x=0;std::size_t i=line_start,last_break=SIZE_MAX;
            for(;i<end;++i){
                if(text[i]==u'\t')out.advance[i]=tab_stop(left+x)-(left+x);
                if(out.wrap && x+out.advance[i]>limit && i>line_start && text[i]!=u' ' && text[i]!=u'\t'){
                    if(last_break!=SIZE_MAX)i=last_break;
                    break;
                }
                out.x[i]=x;x+=out.advance[i];
                if(break_after(text[i]) || (i+1<end && cjk(text[i+1])))last_break=i+1;
            }
            x=i>line_start?out.x[i-1]+out.advance[i-1]:0; // 換行回退後重新計算行尾
            // 行尾連續空白留在本行，不換到下一行開頭。
            while(i<end && text[i]==u' '){out.x[i]=x;x+=out.advance[i];++i;}
            Line line;line.first=line_start;line.last=i;line.paragraph=paragraph;line.paragraph_end=i==end;line.left=left;
            line.width=x;
            std::int32_t ascent=0,descent=0;
            const auto stop=std::max(i,line_start+1);
            for(auto k=line_start;k<stop && k<=size;++k){
                const auto shift=twips_to_pixels(d.format_at(k).offset,measure.dpi);
                ascent=std::max(ascent,metrics[k].ascent+std::max(shift,0));descent=std::max(descent,metrics[k].descent-std::min(shift,0));
            }
            auto height=ascent+descent;
            switch(p.line_rule){
            case 1:height=height*3/2;break;
            case 2:height*=2;break;
            case 3:height=std::max(height,twips_to_pixels(p.line_spacing,measure.dpi));break;
            case 4:height=twips_to_pixels(p.line_spacing,measure.dpi);break;
            case 5:height=static_cast<std::int32_t>(static_cast<std::int64_t>(height)*p.line_spacing/20);break;
            default:break;
            }
            line.height=std::max(height,1);line.ascent=ascent;line.top=top;
            if(out.view && (p.alignment==pfa_center || p.alignment==pfa_right)){
                // 行尾空白不計入對齊寬度
                auto visible=line.width;for(auto k=i;k>line_start && text[k-1]==u' ';--k)visible=out.x[k-1];
                const auto room=std::max(0,limit-visible);line.left+=p.alignment==pfa_center?room/2:room;
            }
            out.width=std::max(out.width,line.left+line.width+right);
            top+=line.height;out.lines.push_back(line);
            if(i==end)out.x[i]=x;
            line_start=i;first_line=false;
        }while(line_start<end);
        top+=twips_to_pixels(p.space_after,measure.dpi);
        if(end>=size)break;
        start=end+1;++paragraph;
    }
    out.height=top;
    return out;
}
std::size_t line_of(const Layout& l,std::size_t position) noexcept{
    if(l.lines.empty())return 0;
    std::size_t index=0;
    for(std::size_t i=0;i<l.lines.size();++i){if(l.lines[i].first>position)break;index=i;
        if(position<l.lines[i].last || (position==l.lines[i].last && (l.lines[i].paragraph_end || i+1==l.lines.size())))return i;}
    return index;
}
Caret caret_at(const Layout& l,std::size_t position) noexcept{
    if(l.lines.empty())return {};
    const auto& line=l.lines[line_of(l,position)];
    const auto x=position<l.x.size()?l.x[std::min(position,line.last)]:0;
    return {line.left+x,line.top,line.height};
}
std::size_t hit_test(const Document& d,const Layout& l,std::int32_t x,std::int32_t y) noexcept{
    if(l.lines.empty())return 0;
    std::size_t index=0;while(index+1<l.lines.size() && y>=l.lines[index].top+l.lines[index].height)++index;
    const auto& line=l.lines[index];const auto local=x-line.left;
    for(auto i=line.first;i<line.last;++i)if(local<l.x[i]+l.advance[i]/2)return i;
    return line_end(d,l,index);
}
std::size_t line_end(const Document& d,const Layout& l,std::size_t index) noexcept{
    if(index>=l.lines.size())return 0;
    const auto& line=l.lines[index];
    // line.last 等於下一行開頭；自動換行的行若回傳它，插入點會畫在下一行。改停在最後一個字元之前，
    // 代理字組整組退回。段落結尾與最後一行沒有這個問題。
    if(line.paragraph_end || index+1>=l.lines.size() || line.last<=line.first)return line.last;
    const auto& t=d.text();auto p=std::min(line.last,t.size());
    if(p>line.first)--p;
    if(p>line.first && t[p]>=0xdc00 && t[p]<=0xdfff && t[p-1]>=0xd800 && t[p-1]<=0xdbff)--p;
    return p;
}
bool word_character(char16_t c) noexcept{
    return (c>=u'0' && c<=u'9') || (c>=u'A' && c<=u'Z') || (c>=u'a' && c<=u'z') || c==u'_' || (c>=0xc0 && c!=0xd7 && c!=0xf7 && !(c>=0x2000 && c<=0x206f) && !(c>=0x3000 && c<=0x303f));
}
std::size_t word_start(const Document& d,std::size_t position) noexcept{
    const auto& t=d.text();position=std::min(position,t.size());
    while(position && t[position-1]==u' ')--position;
    if(position && word_character(t[position-1]))while(position && word_character(t[position-1]))--position;
    else if(position && t[position-1]!=cr)--position;
    return position;
}
std::size_t word_end(const Document& d,std::size_t position) noexcept{
    const auto& t=d.text();position=std::min(position,t.size());
    if(position<t.size() && word_character(t[position]))while(position<t.size() && word_character(t[position]))++position;
    else if(position<t.size() && t[position]!=cr)++position;
    while(position<t.size() && t[position]==u' ')++position;
    return position;
}
std::vector<std::pair<std::size_t,std::size_t>> detect_urls(std::u16string_view text){
    static constexpr std::array<std::u16string_view,9> schemes{u"http://",u"https://",u"ftp://",u"mailto:",u"file://",u"news:",u"nntp://",u"telnet://",u"www."};
    const auto lower=[](char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c+32):c;};
    const auto starts=[&](std::size_t at,std::u16string_view s){
        if(at+s.size()>text.size())return false;
        for(std::size_t i=0;i<s.size();++i)if(lower(text[at+i])!=s[i])return false;
        return true;
    };
    const auto url_char=[](char16_t c){return c>u' ' && c!=u'<' && c!=u'>' && c!=u'"' && c!=0x7f && c!=0x3000 && c!=u'\r';};
    std::vector<std::pair<std::size_t,std::size_t>> out;
    for(std::size_t i=0;i<text.size();){
        if(i && word_character(text[i-1])){++i;continue;}
        bool hit=false;
        for(const auto s:schemes)if(starts(i,s)){
            auto j=i+s.size();while(j<text.size() && url_char(text[j]))++j;
            // 結尾的標點不屬於網址
            while(j>i+s.size() && (text[j-1]==u'.' || text[j-1]==u',' || text[j-1]==u';' || text[j-1]==u':' || text[j-1]==u')' || text[j-1]==u'!' || text[j-1]==u'?' || text[j-1]==u'\''))--j;
            if(j>i+s.size()){out.emplace_back(i,j);i=j;hit=true;}
            break;
        }
        if(!hit)++i;
    }
    return out;
}
}
