namespace {
std::uint32_t gdi_packed_pixel(std::span<const std::uint8_t> row,std::uint32_t x,unsigned depth){
    const auto bit=x*depth;
    if(depth<8)return (row[bit/8]>>(8-depth-bit%8))&((1U<<depth)-1);
    std::uint32_t pixel=0;
    std::memcpy(&pixel,row.data()+bit/8,depth/8);
    return pixel;
}

void gdi_set_packed_pixel(std::span<std::uint8_t> row,std::uint32_t x,unsigned depth,std::uint32_t pixel){
    const auto bit=x*depth;
    if(depth>=8){std::memcpy(row.data()+bit/8,&pixel,depth/8);return;}
    const auto mask=(1U<<depth)-1,shift=8-depth-bit%8;
    auto& byte=row[bit/8];
    byte=static_cast<std::uint8_t>((byte&~(mask<<shift))|((pixel&mask)<<shift));
}

GuestAddress gdi_driver_row(const GuiBitmap& bitmap,std::uint32_t y){
    const auto row=bitmap.signed_height<0?y:bitmap.height-1-y;
    return GuestAddress{bitmap.dib_address+std::uint64_t{row}*bitmap.stride};
}

struct GdiStretchInterval {
    std::int64_t begin,end,denominator;
    std::uint32_t center() const {return static_cast<std::uint32_t>((begin+end)/(2*denominator));}
    std::uint32_t first() const {return static_cast<std::uint32_t>(begin/denominator);}
    std::uint32_t end_pixel() const {return static_cast<std::uint32_t>((end+denominator-1)/denominator);}
    std::uint64_t coverage(std::uint32_t index) const {
        return static_cast<std::uint64_t>(std::min(end,(index+1)*denominator)-std::max(begin,index*denominator));
    }
};

GdiStretchInterval gdi_stretch_interval(std::int32_t pixel,std::int32_t from,std::int32_t to,std::int32_t length){
    const auto delta=std::int64_t{to}-from;
    const auto offset=delta>0?std::int64_t{pixel}-from:std::int64_t{from}-1-pixel;
    return {offset*length,(offset+1)*length,std::abs(delta)};
}

std::vector<std::uint32_t> gdi_sample_pixels(const GuestMemory& memory,const GuiBitmap& bitmap,
        const GuiRect& clipped,const GuiRect& destination,const GuiRect& source){
    const auto coordinate=[&](std::int32_t point,unsigned axis){
        // 以目的像素中心取樣。即使有裁切，仍以原矩形決定伸縮比例。
        const auto cell=gdi_stretch_interval(point,destination[axis],destination[axis+2],source[axis+2]-source[axis]);
        return static_cast<std::uint32_t>(source[axis])+cell.center();
    };
    std::vector<std::uint32_t> columns;
    columns.reserve(static_cast<std::size_t>(clipped[2]-clipped[0]));
    for(auto x=clipped[0];x<clipped[2];++x)columns.push_back(coordinate(x,0));
    std::vector<std::uint32_t> pixels(columns.size()*static_cast<std::size_t>(clipped[3]-clipped[1]));
    std::vector<std::uint8_t> row(bitmap.stride);
    std::uint32_t loaded=UINT32_MAX;
    auto output=pixels.begin();
    for(auto y=clipped[1];y<clipped[3];++y){
        const auto sy=coordinate(y,1);
        if(sy!=loaded){memory.read(gdi_driver_row(bitmap,sy),row);loaded=sy;}
        for(const auto x:columns)*output++=gdi_packed_pixel(row,x,bitmap.bits_per_pixel);
    }
    return pixels;
}

class GdiDriverColor {
    const GuiBitmap& bitmap_;
    DibPixelCodec color_;
    DibRowCodec rows_;
public:
    explicit GdiDriverColor(const GuiBitmap& bitmap)
        :bitmap_(bitmap),color_(bitmap.dib_masks),rows_(bitmap.bits_per_pixel,bitmap.dib_masks,bitmap.dib_palette){}
    std::uint32_t decode(std::uint32_t pixel) const {
        if(bitmap_.bits_per_pixel>8)return color_.decode(pixel);
        return (pixel<bitmap_.dib_palette.size()?bitmap_.dib_palette[pixel]&0xffffffU:0U)|0xff000000U;
    }
    std::uint32_t encode(std::uint32_t rgba,std::uint32_t previous=0,bool preserve=false) const {
        if(bitmap_.bits_per_pixel>8)return color_.encode(rgba,previous);
        std::array<std::uint8_t,1> packed{};
        gdi_set_packed_pixel(packed,0,bitmap_.bits_per_pixel,previous);
        rows_.encode(std::span(&rgba,1),packed,preserve);
        return gdi_packed_pixel(packed,0,bitmap_.bits_per_pixel);
    }
};

constexpr std::array<std::uint32_t,4> gdi_driver_palette_masks(GdiDriverPaletteMode mode){
    if(mode==GdiDriverPaletteMode::rgb)return {0x000000ff,0x0000ff00,0x00ff0000,0};
    if(mode==GdiDriverPaletteMode::bgr)return {0x00ff0000,0x0000ff00,0x000000ff,0};
    return {};
}

struct GdiDriverRgbXlate {
    DibPixelCodec source,destination;
    std::uint32_t translate(std::uint32_t pixel) const {return destination.encode(source.decode(pixel));}
};

struct GdiDriverXlateView {
    static constexpr std::uint32_t trivial=1,table_flag=2,from_cmyk=8,device_icm=16,entry_limit=65536;
    std::uint32_t flags{},size{};
    GdiDriverPaletteMode source{},destination{};

    bool identity() const {return (flags&trivial)!=0;}
    bool table() const {return (flags&table_flag)!=0;}
    bool requires_driver() const {return (flags&(from_cmyk|device_icm))!=0;}
    std::vector<std::uint32_t> read_table(const GuestMemory& memory,std::uint64_t address,std::uint8_t bits) const {
        const auto table_address=memory.load(GuestAddress{address+16},bits);
        if(!size || size>entry_limit || !table_address)throw std::invalid_argument("XLATEOBJ 色彩轉換表不合法");
        std::vector<std::uint32_t> entries(size);
        memory.read(GuestAddress{table_address},{reinterpret_cast<std::uint8_t*>(entries.data()),entries.size()*4});
        return entries;
    }
    std::optional<GdiDriverRgbXlate> direct() const {
        const auto from=gdi_driver_palette_masks(source),to=gdi_driver_palette_masks(destination);
        if(!from[0] || !to[0])return {};
        return GdiDriverRgbXlate{DibPixelCodec(from),DibPixelCodec(to)};
    }
};

GdiDriverXlateView gdi_driver_xlate_view(const GuestMemory& memory,std::uint64_t address){
    std::array<std::uint32_t,4> fields{};
    memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(fields.data()),sizeof(fields)});
    return {fields[1],fields[3],static_cast<GdiDriverPaletteMode>(fields[2]&0xffff),static_cast<GdiDriverPaletteMode>(fields[2]>>16)};
}

struct GdiDriverBlitXlate {
    std::vector<std::uint32_t> table;
    std::optional<GdiDriverRgbXlate> direct;

    bool identity() const {return table.empty() && !direct;}
    bool accepts(std::uint32_t pixel) const {return table.empty() || pixel<table.size();}
    std::uint32_t translate(std::uint32_t pixel) const {
        if(!accepts(pixel))throw std::invalid_argument("XLATEOBJ 來源索引超出表格");
        if(!table.empty())return table[pixel];
        return direct?direct->translate(pixel):pixel;
    }
    std::uint32_t read(const GuestMemory& memory,std::uint64_t address,std::uint8_t bits,unsigned src_depth,unsigned dst_depth){
        if(!address)return 0;
        const auto view=gdi_driver_xlate_view(memory,address);
        if(view.requires_driver())return 50;
        if(view.identity())return 0;
        if(view.table())table=view.read_table(memory,address,bits);
        else{
            direct=view.direct();
            if(!direct || src_depth<24 || dst_depth<24)return 50;
        }
        return 0;
    }
};

struct GdiDriverColorAdjustment {
    std::array<std::uint16_t,3> gamma{10000,10000,10000};
    bool negative{};
    bool neutral()const{return !negative && std::all_of(gamma.begin(),gamma.end(),[](auto value){return value==10000;});}
    std::uint32_t apply(std::uint32_t rgba) const {
        auto result=rgba&0xff000000U;
        for(unsigned channel=0;channel<3;++channel){
            const auto shift=channel*8;
            const auto color=(rgba>>shift)&255U;
            result|=gamma_channel(negative?255-color:color,gamma[channel])<<shift;
        }
        return result;
    }
    std::uint32_t read(const GuestMemory& memory,std::uint64_t address){
        if(!address)return 0;
        std::array<std::uint16_t,12> settings{};
        memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(settings.data()),sizeof(settings)});
        if(settings[0]!=24 || (settings[1]&~3U))return 87;
        std::copy_n(settings.begin()+3,3,gamma.begin());
        if(std::any_of(gamma.begin(),gamma.end(),[](auto v){return v<2500 || v>65000;}))return 87;
        if((settings[1]&2U) || settings[2] || settings[6] || settings[7]!=10000 ||
           std::any_of(settings.begin()+8,settings.end(),[](auto v){return v!=0;}))return 50;
        negative=(settings[1]&1U)!=0;
        return 0;
    }
};

std::vector<std::uint32_t> gdi_filter_stretch(const GuestMemory& memory,const GuiBitmap& src,const GuiBitmap& dst,
        const GuiRect& clipped,const GuiRect& destination,const GuiRect& source,std::uint32_t mode,
        const GdiDriverBlitXlate& translation,const GdiDriverColorAdjustment& adjustment){
    const auto pixels=gdi_sample_pixels(memory,src,source,source,source);
    const auto source_width=source[2]-source[0],source_height=source[3]-source[1];
    const GdiDriverColor source_colors(src),destination_colors(dst);
    std::vector<GdiStretchInterval> columns;
    columns.reserve(static_cast<std::size_t>(clipped[2]-clipped[0]));
    for(auto x=clipped[0];x<clipped[2];++x)columns.push_back(gdi_stretch_interval(x,destination[0],destination[2],source_width));
    std::vector<std::uint32_t> output(columns.size()*static_cast<std::size_t>(clipped[3]-clipped[1]));
    auto written=output.begin();
    const bool halftone=mode==4,bit_and=mode==1;
    const bool adjust=!adjustment.neutral();
    for(auto y=clipped[1];y<clipped[3];++y){
        const auto row=gdi_stretch_interval(y,destination[1],destination[3],source_height);
        const bool reduce_y=source_height>row.denominator;
        const auto top=halftone || reduce_y?row.first():row.center();
        const auto bottom=halftone || reduce_y?row.end_pixel():top+1;
        for(const auto& col:columns){
            const bool reduce_x=source_width>col.denominator;
            const auto left=halftone || reduce_x?col.first():col.center();
            const auto right=halftone || reduce_x?col.end_pixel():left+1;
            auto packed=bit_and?UINT32_MAX:0;
            std::array<std::uint64_t,4> sum{};
            std::uint64_t weight=0;
            for(auto sy=top;sy<bottom;++sy)for(auto sx=left;sx<right;++sx){
                const auto pixel=translation.translate(pixels[std::size_t{sy}*static_cast<std::size_t>(source_width)+sx]);
                if(halftone){
                    auto color=translation.identity()?source_colors.decode(pixel):destination_colors.decode(pixel);
                    if(adjust)color=adjustment.apply(color);
                    const auto area=row.coverage(sy)*col.coverage(sx);
                    weight+=area;
                    for(unsigned channel=0;channel<4;++channel)sum[channel]+=area*((color>>(channel*8))&255U);
                }else if(bit_and)packed&=pixel;
                else packed|=pixel;
            }
            if(halftone){
                std::uint32_t color=0;
                for(unsigned channel=0;channel<4;++channel)color|=static_cast<std::uint32_t>((sum[channel]+weight/2)/weight)<<(channel*8);
                packed=destination_colors.encode(color);
            }
            *written++=packed;
        }
    }
    return output;
}

std::uint32_t gdi_driver_rop(std::uint32_t op,std::uint32_t pattern,std::uint32_t source,std::uint32_t destination){
    std::uint32_t color=0;
    for(unsigned bit=0;bit<8;++bit)if(op&(1U<<bit))
        color|=((bit&4U)?pattern:~pattern)&((bit&2U)?source:~source)&((bit&1U)?destination:~destination);
    return color;
}

std::uint32_t gdi_driver_alpha(std::uint32_t source,std::uint32_t destination,std::uint32_t constant,bool per_pixel){
    const auto round_channel=[](std::uint32_t value){return (value+127)/255;};
    const auto destination_weight=255-(per_pixel?round_channel((source>>24)*constant):constant);
    std::uint32_t result=0;
    for(unsigned channel=0;channel<4;++channel){
        const auto shift=channel*8;
        const auto from=(source>>shift)&255U;
        const auto to=(destination>>shift)&255U;
        const auto blended=per_pixel?round_channel(from*constant)+round_channel(to*destination_weight):
                                     round_channel(from*constant+to*destination_weight);
        result|=std::min(blended,255U)<<shift;
    }
    return result;
}

struct GdiDriverClipView {
    static constexpr std::uint8_t trivial=0,rect=1;
    GuiRect bounds{};
    std::uint8_t complexity{},mode{};
    bool supported() const {return complexity==trivial || (complexity==rect && mode==0);}
};

GdiDriverClipView gdi_driver_clip_view(const GuestMemory& memory,std::uint64_t pointer){
    if(!pointer)return {};
    std::array<std::uint8_t,24> wire{};
    memory.read(GuestAddress{pointer},wire);
    GdiDriverClipView view;
    std::memcpy(view.bounds.data(),wire.data()+4,sizeof(view.bounds));
    view.complexity=wire[20];
    view.mode=wire[22];
    return view;
}

GuiRect gdi_driver_bitmap_bounds(const GuiBitmap& bitmap){
    return {0,0,static_cast<std::int32_t>(bitmap.width),static_cast<std::int32_t>(bitmap.height)};
}

void gdi_driver_intersect(GuiRect& box,const GuiRect& clip){
    for(unsigned axis=0;axis<2;++axis){
        box[axis]=std::max(box[axis],clip[axis]);
        box[axis+2]=std::min(box[axis+2],clip[axis+2]);
    }
}

unsigned gdi_driver_dither_rank(std::int32_t x,std::int32_t y,const std::array<std::int32_t,2>& origin){
    const auto sx=static_cast<std::uint32_t>(x)-static_cast<std::uint32_t>(origin[0]);
    const auto sy=static_cast<std::uint32_t>(y)-static_cast<std::uint32_t>(origin[1]);
    unsigned rank=0;
    for(unsigned bit=0;bit<3;++bit){
        const auto a=(sx>>bit)&1U,b=(sy>>bit)&1U;
        rank=(rank<<2)|((a^b)<<1)|b;
    }
    return rank;
}

std::uint32_t gdi_driver_dither(const GuiBitmap& bitmap,const GdiDriverColor& codec,
        std::uint32_t color,std::uint32_t old,unsigned rank){
    if(bitmap.bits_per_pixel==16){
        auto encoded=old;
        for(unsigned channel=0;channel<3;++channel){
            const auto mask=bitmap.dib_masks[channel];
            const auto shift=std::countr_zero(mask);
            const auto range=mask>>shift;
            const auto scaled=std::uint64_t{(color>>(channel*8))&255U}*range;
            const auto level=static_cast<std::uint32_t>(scaled/255+((scaled%255)*128>(rank*2+1)*255));
            encoded=(encoded&~mask)|(level<<shift);
        }
        return encoded;
    }
    const auto nearest=codec.encode(color,old,true);
    const auto base=codec.decode(nearest);
    if(!((base^color)&0xffffffU))return nearest;
    // 以最近色為基礎，找能沿混色方向降低 RGB 誤差的實際色表入口。
    std::uint32_t alternate=nearest;
    double improvement=0,coverage=0;
    for(std::uint32_t i=0;i<bitmap.dib_palette.size();++i){
        const auto candidate=bitmap.dib_palette[i];
        int direction_sq=0,projection=0;
        for(unsigned shift=0;shift<24;shift+=8){
            const auto component=static_cast<int>((base>>shift)&255U);
            const auto delta=static_cast<int>((candidate>>shift)&255U)-component;
            direction_sq+=delta*delta;
            projection+=delta*(static_cast<int>((color>>shift)&255U)-component);
        }
        if(projection<=0)continue;
        const auto fraction=static_cast<double>(projection)/direction_sq;
        const auto gain=projection*fraction;
        if(gain>improvement){alternate=i;improvement=gain;coverage=fraction;}
    }
    return coverage*128>rank*2+1?alternate:nearest;
}

GuiRegion gdi_driver_line(std::array<std::int32_t,2> start,std::array<std::int32_t,2> end,const GuiRect& clip){
    const std::array delta{std::int64_t{end[0]}-start[0],std::int64_t{end[1]}-start[1]};
    const std::array length{std::abs(delta[0]),std::abs(delta[1])};
    const unsigned major=length[0]>=length[1]?0:1,minor=1-major;
    const auto major_count=length[major];
    if(!major_count)return {};
    const bool forward=delta[major]>=0,positive_minor=delta[minor]>=0;
    // 只走裁剪內的主軸範圍。從原始端點計算次軸，裁剪不會重設線段的取樣相位。
    const auto begin=forward?std::int64_t{clip[major]}-start[major]:std::int64_t{start[major]}-clip[major+2]+1;
    const auto end_step=forward?std::int64_t{clip[major+2]}-start[major]:std::int64_t{start[major]}-clip[major]+1;
    // GDI 整數線段的半格交點取次軸較小的整數，反向繪製也落在同一像素。
    const auto bias=static_cast<std::uint64_t>((major_count-positive_minor)/2);
    const auto minor_span=static_cast<std::uint64_t>(length[minor]);
    const auto major_span=static_cast<std::uint64_t>(major_count);
    GuiRegion runs;
    for(auto step=std::max<std::int64_t>(0,begin);step<std::min(major_count,end_step);++step){
        const auto offset=static_cast<std::int64_t>((static_cast<std::uint64_t>(step)*minor_span+bias)/major_span);
        const auto secondary=std::int64_t{start[minor]}+(positive_minor?offset:-offset);
        if(secondary<clip[minor] || secondary>=clip[minor+2])continue;
        const auto primary=static_cast<std::int32_t>(std::int64_t{start[major]}+(forward?step:-step));
        const auto other=static_cast<std::int32_t>(secondary);
        if(!runs.empty() && runs.back()[minor]==other){
            auto& last=runs.back();
            last[major]=std::min(last[major],primary);
            last[major+2]=std::max(last[major+2],primary+1);
        }else{
            GuiRect pixel{};
            pixel[major]=primary;pixel[minor]=other;
            pixel[major+2]=primary+1;pixel[minor+2]=other+1;
            runs.push_back(pixel);
        }
    }
    return runs;
}

struct GdiDriverLineAttrs {
    static constexpr std::uint32_t geometric=1,alternate=2,start_gap=4;
    std::uint32_t flags{},state{},stroke_style{};
    std::int32_t width{1};
    double geometric_width{},miter{10};
    std::vector<double> dash;
    std::vector<std::uint32_t> stops;

    bool is_geometric() const {return (flags&geometric)!=0;}
    std::uint32_t period() const {return stops.empty()?1:stops.back();}
    std::uint32_t position() const {return ((flags&alternate)?((state>>16)+(state&0xffffU)):state>>16)%period();}
    std::uint32_t pack(std::uint32_t position) const {return (flags&alternate)?position:position<<16;}

    bool read(const GuestMemory& memory,std::uint64_t address,std::uint8_t bits){
        if(!address)return false;
        std::array<std::uint32_t,6> fields{};
        memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(fields.data()),sizeof(fields)});
        flags=fields[0];
        if(flags&~15U)return false;
        if(is_geometric()){
            if((flags&alternate) || fields[1]>2 || fields[2]>2)return false;
            geometric_width=std::bit_cast<float>(fields[3]);
            if(!std::isfinite(geometric_width) || geometric_width<=0)return false;
            if(fields[1]==2){
                miter=std::bit_cast<float>(fields[4]);
                if(!std::isfinite(miter) || miter<=0)return false;
            }
            stroke_style=(fields[1]<<12)|(fields[2]<<8);
        }else{
            width=std::bit_cast<std::int32_t>(fields[3]);
            if(width<0)return false;
            width=std::max(1,width);
            state=static_cast<std::uint32_t>(memory.load(GuestAddress{address+24U+bits/8U},32));
            if(flags&alternate){stops={1,2};return true;}
        }
        const auto entries=memory.load(GuestAddress{address+24},bits);
        if(!entries)return true;
        const auto count=fields[5];
        if(!count || count>4096)return false;
        double cycle=0;
        dash.reserve(count);
        for(std::uint32_t i=0;i<count;++i){
            const auto raw=static_cast<std::uint32_t>(memory.load(GuestAddress{entries+std::uint64_t{i}*4U},32));
            const double length=is_geometric()?static_cast<double>(std::bit_cast<float>(raw)):
                static_cast<double>(std::bit_cast<std::int32_t>(raw));
            if(!std::isfinite(length) || length<0)return false;
            dash.push_back(length);
            cycle+=length;
        }
        if(cycle==0)return false;
        if(count&1U){
            // 奇數長度的圖樣走兩遍才會回到同一畫線／空白狀態。
            dash.reserve(2U*count);
            for(std::uint32_t i=0;i<count;++i)dash.push_back(dash[i]);
            cycle*=2;
        }
        if(!is_geometric()){
            if(cycle>65536)return false;
            std::uint32_t end=0;
            for(const auto length:dash){end+=static_cast<std::uint32_t>(length);stops.push_back(end);}
        }
        return true;
    }
};

std::array<std::array<std::int32_t,2>,4> gdi_driver_corners(const GuiRect& box){
    return {{{box[0],box[1]},{box[2],box[1]},{box[2],box[3]},{box[0],box[3]}}};
}

struct GdiDriverCosmeticEdge {
    std::array<std::int32_t,2> from,to;
    unsigned major{};
    std::int32_t begin{},end{},lane_begin{},lane_end{};
    std::uint32_t phase{};

    bool forward() const {return to[major]>from[major];}
    std::int32_t pixel(std::int32_t step) const {return from[major]+(forward()?step:-step);}
};

template<typename Emit>
std::uint32_t gdi_driver_cosmetic_edges(const GuiRect& box,const GuiRect& clip,const GdiDriverLineAttrs& attrs,Emit&& emit){
    auto phase=attrs.position();
    if(gui_rect_empty(box))return phase;
    const auto corners=gdi_driver_corners(box);
    const auto before=(attrs.width-1)/2,after=attrs.width-before;
    for(std::size_t i=0;i<corners.size();++i){
        const auto from=corners[i],to=corners[(i+1)%corners.size()];
        const unsigned major=from[0]==to[0]?1U:0U,minor=1U-major;
        const bool forward=to[major]>from[major];
        const auto length=std::abs(to[major]-from[major]);
        // 列舉與描邊共用原始像素索引。離開裁剪區的部分也會讓虛線相位前進。
        const auto begin=forward?clip[major]-from[major]:from[major]-clip[major+2]+1;
        const auto end=forward?clip[major+2]-from[major]:from[major]-clip[major]+1;
        const auto lane_begin=std::max(clip[minor],from[minor]-before);
        const auto lane_end=std::min(clip[minor+2],from[minor]+after);
        if(std::max(0,begin)<std::min(length,end) && lane_begin<lane_end)
            emit(GdiDriverCosmeticEdge{from,to,major,std::max(0,begin),std::min(length,end),lane_begin,lane_end,phase});
        phase=(phase+static_cast<std::uint32_t>(length))%attrs.period();
    }
    return phase;
}

void gdi_driver_append_cosmetic(const GdiDriverCosmeticEdge& edge,const GdiDriverLineAttrs& attrs,GuiRegion& runs){
    const auto append=[&](auto begin,auto end){
        const auto a=edge.pixel(begin),b=edge.pixel(end-1);
        GuiRect rectangle{};
        const auto major=edge.major,minor=1U-major;
        rectangle[major]=std::min(a,b);rectangle[major+2]=std::max(a,b)+1;
        rectangle[minor]=edge.lane_begin;rectangle[minor+2]=edge.lane_end;
        runs.push_back(rectangle);
    };
    if(attrs.stops.empty()){append(edge.begin,edge.end);return;}
    for(auto step=edge.begin;step<edge.end;){
        const auto position=(edge.phase+static_cast<std::uint32_t>(step))%attrs.period();
        const auto stop=std::upper_bound(attrs.stops.begin(),attrs.stops.end(),position);
        const auto next=std::min(edge.end,step+static_cast<std::int32_t>(*stop-position));
        const bool gap=((stop-attrs.stops.begin())%2)!=0;
        if(gap==((attrs.flags&GdiDriverLineAttrs::start_gap)!=0))append(step,next);
        step=next;
    }
}

GuiRegion gdi_driver_geometric_stroke(const GuiRect& box,const GuiRect& clip,GdiDriverLineAttrs& attrs){
    if(gui_rect_empty(box) || gui_rect_empty(clip))return {};
    std::vector<GuiPathPoint> path;
    for(const auto& corner:gdi_driver_corners(box))path.push_back({static_cast<double>(corner[0]),static_cast<double>(corner[1]),2});
    path.front().type=6;path.back().type|=1;
    double phase=0;
    if(!attrs.dash.empty() && (attrs.flags&GdiDriverLineAttrs::start_gap)){
        std::rotate(attrs.dash.begin(),attrs.dash.begin()+1,attrs.dash.end());
        for(auto it=attrs.dash.begin();it!=attrs.dash.end()-1;++it)phase+=*it;
    }
    return native_path_region(native_stroke_path(path,{1,0,0,1,0,0},attrs.geometric_width,
        attrs.stroke_style,attrs.miter,attrs.dash,phase),2,clip);
}
}

#include "windows_gdi_driver_plg.inc"

namespace {
struct GdiDriverGlyphSet {
    struct Glyph {
        std::uint16_t unicode, handle;
    };
    struct Run {
        std::size_t first, count;
    };
    std::vector<Glyph> glyphs;
    std::vector<Run> runs;

    static GdiDriverGlyphSet build(std::uint32_t page, std::uint32_t first, std::uint32_t count) {
        GdiDriverGlyphSet set;
        set.glyphs.reserve(count);
        for (auto code = first; code < first + count; ++code) {
            const std::size_t width = code <= 0xff ? 1U : 2U;
            const std::array bytes{static_cast<char>(code >> 8), static_cast<char>(code & 0xff)};
            const std::string_view encoded(bytes.data() + bytes.size() - width, width);
            auto decoded = page == 1252 ? std::optional{cp1252_to_utf16(encoded)} : windows_nls_decode(encoded, page, true);
            if (!decoded || decoded->size() != 1) continue;
            const auto unicode = decoded->front();
            if (unicode >= 0xd800 && unicode <= 0xdfff) continue;
            set.glyphs.push_back({unicode, static_cast<std::uint16_t>(code)});
        }
        // 同一個 Unicode 字元可能有多個碼頁代碼，保留最小的代碼作為字形代號。
        std::ranges::sort(set.glyphs, [](const Glyph& a, const Glyph& b) {
            return std::pair{a.unicode, a.handle} < std::pair{b.unicode, b.handle};
        });
        const auto duplicates = std::ranges::unique(set.glyphs, {}, &Glyph::unicode);
        set.glyphs.erase(duplicates.begin(), duplicates.end());
        for (std::size_t i = 0; i < set.glyphs.size(); ++i) {
            if (i && set.glyphs[i].unicode == set.glyphs[i - 1].unicode + 1 && set.runs.back().count < UINT16_MAX)
                ++set.runs.back().count;
            else
                set.runs.push_back({i, 1});
        }
        return set;
    }

    std::size_t wire_size(std::size_t pointer_size) const {
        return 16 + runs.size() * 2 * pointer_size + glyphs.size() * sizeof(std::uint32_t);
    }

    void pack(std::span<std::uint8_t> wire, std::uint64_t address, std::size_t pointer_size) const {
        const auto run_size = 2 * pointer_size;
        const auto glyph_offset = 16 + runs.size() * run_size;
        const auto put = [&](std::size_t at, auto value) {
            std::memcpy(wire.data() + at, &value, sizeof(value));
        };
        const auto uses_16bit_handles = std::ranges::any_of(glyphs, [](const Glyph& glyph) { return glyph.handle > 0xff; });
        put(0, static_cast<std::uint32_t>(wire.size()));
        put(4, uses_16bit_handles ? UINT32_C(4) : UINT32_C(2));
        put(8, static_cast<std::uint32_t>(glyphs.size()));
        put(12, static_cast<std::uint32_t>(runs.size()));
        for (std::size_t i = 0; i < runs.size(); ++i) {
            const auto offset = 16 + i * run_size;
            put(offset, glyphs[runs[i].first].unicode);
            put(offset + 2, static_cast<std::uint16_t>(runs[i].count));
            const auto pointer = address + glyph_offset + runs[i].first * sizeof(std::uint32_t);
            std::memcpy(wire.data() + offset + pointer_size, &pointer, pointer_size);
        }
        for (std::size_t i = 0; i < glyphs.size(); ++i)
            put(glyph_offset + i * sizeof(std::uint32_t), static_cast<std::uint32_t>(glyphs[i].handle));
    }
};
}

std::optional<std::uint32_t> WindowsServices::invoke_gdi_driver_surface(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);
    const auto name=service.symbol;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const bool creating=name=="NtGdiEngCreateBitmap";
    const bool translate_pixel=name=="NtGdiXLATEOBJ_iXlate";
    const bool stroke_fill=name=="NtGdiEngStrokeAndFillPath",stroke=name=="NtGdiEngStrokePath" || stroke_fill;
    const auto fail=[&](std::uint32_t error){if(!creating)last_error_=error;return finish(translate_pixel || stroke?UINT32_MAX:0U);};
    constexpr std::uint32_t top_down=1,no_zero_init=2,user_memory=8;
    const std::uint8_t bits=x86_?32:64;
    const auto surface_handle=[&](const GdiDriverSurfaces& surfaces,std::uint64_t object){
        const auto found=surfaces.locked.find(object);
        if(found==surfaces.locked.end())return UINT64_C(0);
        const auto generation=runtime_.heap_generations.find(object);
        const auto& entry=surfaces.bitmaps.at(found->second);
        return generation!=runtime_.heap_generations.end() && generation->second==entry.generation?found->second:0;
    };

    try{
        if (name == "NtGdiEngComputeGlyphSet" || name == "EngComputeGlyphSet") {
            const auto page = resolve_ansi_alias(d(0));
            const auto first = d(1), count = d(2);
            const auto info = windows_nls_codepage(page);
            if (!info || first > UINT16_MAX || !count || count > UINT16_MAX + 1U - first ||
                (info->maximum_character_bytes == 1 && (first > UINT8_MAX || count > UINT8_MAX + 1U - first)))
                return fail(87);
            const auto set = GdiDriverGlyphSet::build(page, first, count);
            if (set.glyphs.empty()) return fail(1113);

            const std::size_t pointer_size = bits / 8;
            std::vector<std::uint8_t> wire(set.wire_size(pointer_size));
            auto& generations = gdi_driver_surfaces(processes_, true)->glyph_set_generations;
            const auto address = allocate_heap(memory, wire.size());
            if (!address) return fail(8);
            try {
                set.pack(wire, address, pointer_size);
                memory.write(GuestAddress{address}, wire);
                generations.insert_or_assign(address, runtime_.heap_generations.at(address));
            } catch (...) {
                (void)free_heap(memory, address, state);
                throw;
            }
            return finish(address);
        }
        if (name == "NtGdiUMPDEngFreeUserMem" || name == "EngFreeMem") {
            const bool native = name == "NtGdiUMPDEngFreeUserMem";
            const auto address = native ? memory.load(GuestAddress{arg(0)}, bits) : arg(0);
            auto* objects = gdi_driver_surfaces(processes_);
            if (!objects) return fail(6);
            auto& generations = objects->glyph_set_generations;
            const auto owner = generations.find(address);
            if (owner == generations.end()) return fail(6);
            const auto generation = runtime_.heap_generations.find(address);
            if (generation == runtime_.heap_generations.end() || generation->second != owner->second) {
                generations.erase(owner);
                return fail(6);
            }
            if (!free_heap(memory, address, state)) return fail(6);
            generations.erase(owner);
            return finish(native);
        }
        if(name=="NtGdiEngCreatePalette"){
            const auto mode=static_cast<GdiDriverPaletteMode>(d(0));
            const bool indexed=mode==GdiDriverPaletteMode::indexed;
            const auto count=d(1);
            auto masks=gdi_driver_palette_masks(mode);
            if(mode==GdiDriverPaletteMode::bitfields){
                masks={d(3),d(4),d(5),0};
                if(!valid_dib_masks(masks,32))return fail(87);
            }else if(!indexed && !masks[0] && mode!=GdiDriverPaletteMode::cmyk)return fail(87);
            if(indexed?(!count || count>65535 || !arg(2)):count!=0)return fail(87);
            GuiState::Palette palette;
            if(indexed){
                palette.entries.resize(count);
                memory.read(GuestAddress{arg(2)},{reinterpret_cast<std::uint8_t*>(palette.entries.data()),count*4U});
                for(auto& color:palette.entries)color&=0xffffff;
            }
            auto& formats=gdi_driver_surfaces(processes_,true)->palettes;
            const auto handle=gui_.next_object;
            formats.emplace(handle,GdiDriverSurfaces::Palette{mode,masks});
            try{gui_.palettes.emplace(handle,std::move(palette));}
            catch(...){formats.erase(handle);throw;}
            ++gui_.next_object;
            return finish(handle);
        }
        if(name=="NtGdiEngDeletePalette"){
            const auto palette=arg(0);
            const auto* objects=gdi_driver_surfaces(processes_);
            if(!objects || !objects->palettes.contains(palette) || !gui_.palettes.contains(palette))return fail(6);
            return finish(nested_service(state,memory,"gdi32.dll","DeleteObject",{palette}));
        }
        if(translate_pixel || name=="NtGdiXLATEOBJ_cGetPalette"){
            const auto address=arg(0);
            if(!address)return translate_pixel?fail(87):finish(0);
            const auto view=gdi_driver_xlate_view(memory,address);
            if(translate_pixel){
                const auto pixel=d(1);
                if(view.requires_driver())return fail(50);
                if(view.identity())return finish(pixel);
                if(view.table()){
                    if(pixel>=view.size || view.size>GdiDriverXlateView::entry_limit)return fail(87);
                    const auto table=memory.load(GuestAddress{address+16},bits);
                    const auto offset=std::uint64_t{pixel}*4;
                    if(!table)return fail(87);
                    if(table>UINT64_MAX-offset)return fail(998);
                    return finish(memory.load(GuestAddress{table+offset},32));
                }
                const auto direct=view.direct();
                return direct?finish(direct->translate(pixel)):fail(50);
            }
            const auto kind=d(1);
            if(kind<1 || kind>5)return fail(87);
            if(kind==3 || view.requires_driver())return fail(50);
            const auto mode=kind==1 || kind==4?view.source:view.destination;
            if(kind<=3){
                // 公開 XLATEOBJ 的 pulXlate 儲存轉換索引。索引色色表屬於 GDI 私有的來源／目的物件。
                return mode==GdiDriverPaletteMode::indexed?fail(50):finish(0);
            }
            if(mode==GdiDriverPaletteMode::bitfields)return fail(50);
            const auto masks=gdi_driver_palette_masks(mode);
            if(!masks[0])return finish(0);
            const auto output=arg(3);
            if(!output)return finish(3);
            const auto count=std::min(d(2),3U);
            if(count)memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(masks.data()),count*4U});
            return finish(count);
        }
        const bool clip_call=name=="NtGdiEngCreateClip" || name=="NtGdiEngDeleteClip" || name.starts_with("NtGdiCLIPOBJ_");
        const bool path_call=name=="NtGdiEngDeletePath" || name.starts_with("NtGdiPATHOBJ_");
        if(clip_call || path_call){
            constexpr std::size_t path_header=8,path_points=32;
            constexpr std::uint32_t all_integers=4,enum_as_integers=8;
            const bool create_clip=name=="NtGdiEngCreateClip";
            auto* objects=gdi_driver_surfaces(processes_,create_clip);
            if(!objects)return fail(6);
            const auto make_object=[&](auto& entries,auto entry,std::span<const std::uint8_t> wire){
                const auto address=allocate_heap(memory,wire.size());
                if(!address)return fail(8);
                try{
                    memory.write(GuestAddress{address},wire);
                    entry.generation=runtime_.heap_generations.at(address);
                    entries.insert_or_assign(address,std::move(entry));
                }catch(...){(void)free_heap(memory,address,state);throw;}
                return finish(address);
            };
            if(create_clip){
                const std::array<std::uint8_t,24> wire{};
                return make_object(objects->clips,GdiDriverSurfaces::Clip{},wire);
            }
            const auto address=arg(0);
            const auto generation=runtime_.heap_generations.find(address);
            const auto lookup=[&](auto& entries){
                const auto found=entries.find(address);
                if(found!=entries.end() && (generation==runtime_.heap_generations.end() || found->second.generation!=generation->second)){
                    entries.erase(found);
                    return entries.end();
                }
                return found;
            };
            if(clip_call){
                const auto found=lookup(objects->clips);
                if(found==objects->clips.end())return fail(6);
                auto& clip=found->second;
                if(name=="NtGdiEngDeleteClip"){
                    if(!free_heap(memory,address,state))return fail(6);
                    objects->clips.erase(found);
                    return finish(0);
                }
                const auto view=gdi_driver_clip_view(memory,address);
                if(!view.supported())return fail(50);
                const auto rectangle=gui_rect_empty(view.bounds)?std::optional<GuiRect>{}:view.bounds;
                if(name=="NtGdiCLIPOBJ_cEnumStart"){
                    if(d(2)!=0 || d(3)>4)return fail(87);
                    // 呼叫端建立的裁剪沒有繪圖範圍子集，其單一矩形也是完整區域。
                    clip.pending=rectangle;
                    clip.started=true;
                    return finish(rectangle.has_value());
                }
                if(name=="NtGdiCLIPOBJ_bEnum"){
                    const auto capacity=d(1);
                    const auto output=arg(2);
                    if(!output)return fail(87);
                    if(capacity<sizeof(std::uint32_t))return fail(122);
                    const auto pending=clip.started?clip.pending:rectangle;
                    const bool emit=pending && capacity>=sizeof(std::uint32_t)+sizeof(GuiRect);
                    std::array<std::int32_t,5> wire{};
                    wire[0]=emit;
                    if(emit)std::copy(pending->begin(),pending->end(),wire.begin()+1);
                    memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(wire.data()),emit?sizeof(wire):sizeof(wire[0])});
                    clip.started=true;
                    clip.pending=emit?std::nullopt:pending;
                    return finish(clip.pending.has_value());
                }
                GuiRect fixed{};
                if(rectangle){
                    if(std::any_of(rectangle->begin(),rectangle->end(),[](auto value){return value<INT32_MIN/16 || value>INT32_MAX/16;}))return fail(87);
                    std::transform(rectangle->begin(),rectangle->end(),fixed.begin(),[](auto value){return value*16;});
                }
                const auto corners=[](const GuiRect& r){return std::array{r[0],r[1],r[2],r[1],r[2],r[3],r[0],r[3]};};
                std::array<std::uint8_t,path_header+2*path_points> wire{};
                const std::array header{all_integers,rectangle?4U:0U};
                std::memcpy(wire.data(),header.data(),path_header);
                if(rectangle){
                    const auto fixed_points=corners(fixed),integer_points=corners(*rectangle);
                    std::memcpy(wire.data()+path_header,fixed_points.data(),path_points);
                    std::memcpy(wire.data()+path_header+path_points,integer_points.data(),path_points);
                }
                GdiDriverSurfaces::Path entry;
                entry.fixed_bounds=fixed;
                entry.pending=rectangle.has_value();
                return make_object(objects->paths,std::move(entry),wire);
            }
            const auto found=lookup(objects->paths);
            if(found==objects->paths.end())return fail(6);
            auto& path=found->second;
            if(name=="NtGdiEngDeletePath"){
                if(!free_heap(memory,address,state))return fail(6);
                objects->paths.erase(found);
                return finish(0);
            }
            if(name=="NtGdiPATHOBJ_vEnumStart"){
                path.pending=!gui_rect_empty(path.fixed_bounds);
                return finish(0);
            }
            if(name=="NtGdiPATHOBJ_vEnumStartClipLines"){
                const auto surface=surface_handle(*objects,arg(2));
                if(!surface)return fail(6);
                auto box=gdi_driver_bitmap_bounds(gui_.bitmaps.at(surface));
                const auto clip=gdi_driver_clip_view(memory,arg(1));
                if(!clip.supported())return fail(50);
                if(clip.complexity==GdiDriverClipView::rect)gdi_driver_intersect(box,clip.bounds);
                GdiDriverLineAttrs attrs;
                if(!attrs.read(memory,arg(3),bits) || attrs.is_geometric())return fail(87);
                auto rectangle=path.fixed_bounds;
                for(auto& coordinate:rectangle)coordinate/=16;
                std::vector<GdiDriverSurfaces::Path::ClipLine> lines;
                gdi_driver_cosmetic_edges(rectangle,box,attrs,[&](const GdiDriverCosmeticEdge& edge){
                    for(auto lane=edge.lane_begin;lane<edge.lane_end;++lane){
                        const auto minor=1U-edge.major;
                        auto from=edge.from,to=edge.to;
                        from[minor]=to[minor]=lane;
                        lines.push_back({{from[0]*16,from[1]*16,to[0]*16,to[1]*16},attrs.pack(edge.phase),1,{edge.begin,edge.end-1}});
                    }
                });
                path.clip_lines=std::move(lines);
                path.next_clip_line=0;
                return finish(0);
            }
            if(name=="NtGdiPATHOBJ_bEnumClipLines"){
                using ClipLine=GdiDriverSurfaces::Path::ClipLine;
                static_assert(sizeof(ClipLine)==32 && offsetof(ClipLine,run)==24);
                const auto output=arg(2);
                if(!output)return fail(87);
                if(d(1)<sizeof(ClipLine))return fail(122);
                const bool pending=path.next_clip_line<path.clip_lines.size();
                const ClipLine empty{};
                const auto& line=pending?path.clip_lines[path.next_clip_line]:empty;
                memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(&line),pending?sizeof(line):offsetof(ClipLine,run)});
                if(pending)++path.next_clip_line;
                return finish(path.next_clip_line<path.clip_lines.size());
            }
            const auto output=arg(1);
            if(!output)return fail(87);
            if(name=="NtGdiPATHOBJ_vGetBounds"){
                memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(path.fixed_bounds.data()),sizeof(GuiRect)});
                return finish(0);
            }
            constexpr std::uint32_t closed_figure=0xf; // 開始、結束、重設樣式及封閉。
            const bool integer_points=(memory.load(GuestAddress{address},32)&enum_as_integers)!=0;
            const std::uint64_t points=path.pending?address+path_header+(integer_points?path_points:0):0;
            const auto flags=path.pending?closed_figure:0;
            const auto count=path.pending?4U:0;
            const std::array fields{std::uint64_t{flags}|(std::uint64_t{count}<<32),points};
            memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(fields.data()),path_header+bits/8});
            path.pending=false;
            return finish(0); // 目前只有一個封閉子路徑，傳回此筆資料後即列舉完畢。
        }
        if(creating){
            constexpr std::array<std::uint16_t,7> depth{0,1,4,8,16,24,32};
            const auto dimensions=arg(0);
            const auto width=static_cast<std::uint32_t>(dimensions),height=static_cast<std::uint32_t>(dimensions>>32);
            const auto pitch=d(1),format=d(2),flags=d(3);
            const auto external=arg(4);
            if(!width || !height || width>16384 || height>16384 || std::uint64_t{width}*height>64*1024*1024 ||
               !format || format>=depth.size() || (flags&~(top_down|no_zero_init|user_memory)))return finish(0);
            const auto bpp=depth[format];
            const auto minimum_stride=((width*bpp+31)/32)*4;
            const auto stride=pitch?pitch:minimum_stride;
            const auto size=std::uint64_t{stride}*height;
            if(stride<minimum_stride || (stride&3U) || stride>INT32_MAX || size>UINT32_MAX || size>memory.limit())return finish(0);
            if(external)memory.check(GuestAddress{external},size,Access::Read);
            auto* surfaces=gdi_driver_surfaces(processes_,true);
            const auto saved_error=last_error_;
            const auto signed_height=static_cast<std::int32_t>(height)*(flags&top_down?-1:1);
            const auto handle=create_dib_bitmap_with_storage(memory,state,width,signed_height,bpp,stride,0,0,external);
            last_error_=saved_error;
            if(!handle)return finish(0);
            try{surfaces->bitmaps.emplace(handle,GdiDriverSurfaces::Bitmap{format,flags});}
            catch(...){(void)nested_service(state,memory,"gdi32.dll","DeleteObject",{handle});throw;}
            return finish(handle);
        }

        auto* surfaces=gdi_driver_surfaces(processes_);
        if(!surfaces)return fail(6);
        if(name=="NtGdiEngLockSurface" || name=="NtGdiEngDeleteSurface"){
            const auto handle=arg(0);
            const auto item=surfaces->bitmaps.find(handle);
            if(item==surfaces->bitmaps.end() || !gui_.bitmaps.contains(handle))return fail(6);
            if(name=="NtGdiEngDeleteSurface")return finish(nested_service(state,memory,"gdi32.dll","DeleteObject",{handle}));

            auto& entry=item->second;
            if(entry.locks){
                const auto generation=runtime_.heap_generations.find(entry.user_object);
                if(entry.locks==UINT32_MAX || generation==runtime_.heap_generations.end() || generation->second!=entry.generation)return fail(6);
                ++entry.locks;
                return finish(entry.user_object);
            }
            const auto& bitmap=gui_.bitmaps.at(handle);
            const auto size=x86_?52U:80U,pixels_at=x86_?28U:48U;
            const auto pointer_size=x86_?4U:8U;
            const auto object=allocate_heap(memory,size);
            if(!object)return fail(8);
            try{
                // SURFOBJ 的前四欄為指標大小。正向列用正 lDelta，反向列由邏輯頂端往回讀。
                memory.write(GuestAddress{object},std::span<const std::uint8_t>(std::array<std::uint8_t,80>{}).first(size));
                const auto write=[&](unsigned offset,std::uint8_t width,std::uint64_t value){memory.store(GuestAddress{object+offset},width,value);};
                write(pointer_size,bits,handle);
                write(4*pointer_size,32,bitmap.width);
                write(4*pointer_size+4,32,bitmap.height);
                write(4*pointer_size+8,32,std::uint64_t{bitmap.stride}*bitmap.height);
                write(pixels_at,bits,bitmap.dib_address);
                write(pixels_at+pointer_size,bits,gdi_driver_row(bitmap,0).value);
                const auto delta=static_cast<std::int32_t>(bitmap.stride)*(bitmap.signed_height<0?1:-1);
                write(pixels_at+2*pointer_size,32,static_cast<std::uint32_t>(delta));
                write(pixels_at+2*pointer_size+4,32,handle);
                write(pixels_at+2*pointer_size+8,32,entry.format);
                write(pixels_at+2*pointer_size+14,16,entry.flags&~(bitmap.dib_external?no_zero_init:0));
                const auto generation=runtime_.heap_generations.at(object);
                surfaces->locked.emplace(object,handle);
                entry.user_object=object;entry.generation=generation;entry.locks=1;
            }catch(...){(void)free_heap(memory,object,state);throw;}
            return finish(object);
        }

        const auto locked_handle=[&](std::uint64_t object){return surface_handle(*surfaces,object);};
        const auto destination=locked_handle(arg(0));
        if(!destination)return fail(6);
        if(name=="NtGdiEngUnlockSurface"){
            auto& entry=surfaces->bitmaps.at(destination);
            if(--entry.locks==0){
                surfaces->locked.erase(entry.user_object);
                (void)free_heap(memory,entry.user_object,state);
                entry.user_object=entry.generation=0;
            }
            return finish(0);
        }

        auto& dst=gui_.bitmaps.at(destination);
        const auto surface_bounds=gdi_driver_bitmap_bounds(dst);
        if(name=="NtGdiEngPlgBlt"){
            const auto source=locked_handle(arg(1)),mask_handle=locked_handle(arg(2));
            if(!source || (arg(2) && !mask_handle))return fail(6);
            const auto& src=gui_.bitmaps.at(source);
            const auto* mask=mask_handle?&gui_.bitmaps.at(mask_handle):nullptr;
            const auto mode=d(10);
            if(mode<1 || mode>4 || !arg(7) || !arg(8) || (mask && (mask->bits_per_pixel!=1 || !arg(9))))return fail(87);
            GuiRect source_box{};
            memory.read(GuestAddress{arg(8)},{reinterpret_cast<std::uint8_t*>(source_box.data()),sizeof(source_box)});
            if(gui_rect_empty(source_box) || source_box[0]<0 || source_box[1]<0 ||
               static_cast<std::uint32_t>(source_box[2])>src.width || static_cast<std::uint32_t>(source_box[3])>src.height)return fail(87);
            const auto width=source_box[2]-source_box[0],height=source_box[3]-source_box[1];
            const GuiRect local{0,0,width,height};
            GuiRect mask_box{};
            if(mask){
                std::array<std::int32_t,2> origin{};
                memory.read(GuestAddress{arg(9)},{reinterpret_cast<std::uint8_t*>(origin.data()),sizeof(origin)});
                const auto right=std::int64_t{origin[0]}+width,bottom=std::int64_t{origin[1]}+height;
                if(origin[0]<0 || origin[1]<0 || right>mask->width || bottom>mask->height)return fail(87);
                mask_box={origin[0],origin[1],static_cast<std::int32_t>(right),static_cast<std::int32_t>(bottom)};
            }
            std::array<std::int32_t,6> fixed{};
            memory.read(GuestAddress{arg(7)},{reinterpret_cast<std::uint8_t*>(fixed.data()),sizeof(fixed)});
            const GdiPlgMap map(fixed,width,height);
            if(!map.determinant)return fail(87);
            std::array<double,6> edges{};
            // POINTFIX 以整數為像素中心，Metal 與 GDI 共用 raster 以半整數為像素中心。
            std::transform(fixed.begin(),fixed.end(),edges.begin(),[](auto value){return value/16.0+0.5;});
            const auto transform=gui_parallelogram_transform(edges,width,height);
            auto box=surface_bounds;
            gdi_driver_intersect(box,gui_transform_bounds(transform,local));
            if(const auto clip=arg(3);clip){
                const auto view=gdi_driver_clip_view(memory,clip);
                if(!view.supported())return fail(50);
                if(view.complexity==GdiDriverClipView::rect)gdi_driver_intersect(box,view.bounds);
            }
            if(gui_rect_empty(box))return finish(1);
            GdiDriverBlitXlate translation;
            if(const auto error=translation.read(memory,arg(4),bits,src.bits_per_pixel,dst.bits_per_pixel);error)return fail(error);
            if(mode!=4 && translation.identity() && src.bits_per_pixel!=dst.bits_per_pixel)return fail(87);
            GdiDriverColorAdjustment adjustment;
            std::array<std::int32_t,2> brush_origin{};
            if(mode==4){
                if(const auto error=adjustment.read(memory,arg(5));error)return fail(error);
                if(dst.bits_per_pixel<=16 && arg(6))memory.read(GuestAddress{arg(6)},
                    {reinterpret_cast<std::uint8_t*>(brush_origin.data()),sizeof(brush_origin)});
            }
            if(!flush_gdi_batch(memory))return finish(0);
            const auto size=std::size_t{dst.stride}*dst.height;
            const GuestAddress storage{dst.dib_address};
            memory.check(storage,size,Access::Read);
            memory.check(storage,size,Access::Write);
            if(mode==3 && !mask && translation.identity() && dst.bits_per_pixel>=24 && src.dib_masks==dst.dib_masks &&
               map.metal_exact(transform,box)){
                const auto input=raster_for_target(memory,0,source,false),output=raster_for_target(memory,0,destination,false);
                if(input && output){
                    GuiDc device;
                    device.world=transform;device.clip=box;device.clipped=true;
                    output->blit(*input,local,source_box,device,UINT32_MAX);
                    dst.pixels=std::move(output->snapshot().pixels);
                    export_dib_bitmap(memory,destination);
                    return finish(1);
                }
            }
            const auto pixels=gdi_sample_pixels(memory,src,source_box,source_box,source_box);
            const auto mask_pixels=mask?gdi_sample_pixels(memory,*mask,mask_box,mask_box,mask_box):std::vector<std::uint32_t>{};
            const auto area=std::abs(static_cast<double>(map.determinant));
            const std::array reduce{
                16*std::hypot(static_cast<double>(map.vy),static_cast<double>(map.vx))*width>area*(1+1e-12),
                16*std::hypot(static_cast<double>(map.uy),static_cast<double>(map.ux))*height>area*(1+1e-12)};
            const bool filter=mode==4 || (mode!=3 && (reduce[0] || reduce[1]));
            // 來源與遮罩先封存，目的位元最後一起寫回。重疊表面或失敗的查表都不會污染後續像素。
            const GdiDriverColor src_colors(src),dst_colors(dst);
            std::vector<std::uint8_t> bytes(size);
            memory.read(storage,bytes);
            for(auto y=box[1];y<box[3];++y){
                const auto offset=gdi_driver_row(dst,static_cast<std::uint32_t>(y)).value-storage.value;
                auto row=std::span(bytes).subspan(offset,dst.stride);
                for(auto x=box[0];x<box[2];++x){
                    std::array<std::int32_t,2> pixel{};
                    if(!map.nearest(x,y,pixel))continue;
                    const auto i=static_cast<std::size_t>(pixel[1])*static_cast<std::size_t>(width)+static_cast<std::size_t>(pixel[0]);
                    if(mask && !mask_pixels[i])continue;
                    auto color=filter?gdi_plg_filter(map,x,y,pixel,pixels,mask_pixels,translation,src_colors,dst_colors,adjustment,reduce,mode):
                        translation.translate(pixels[i]);
                    const auto column=static_cast<std::uint32_t>(x);
                    if(mode==4){
                        const auto old=gdi_packed_pixel(row,column,dst.bits_per_pixel);
                        color=dst.bits_per_pixel<=16?gdi_driver_dither(dst,dst_colors,color,old,gdi_driver_dither_rank(x,y,brush_origin)):
                            dst_colors.encode(color,old,true);
                    }
                    gdi_set_packed_pixel(row,column,dst.bits_per_pixel,color);
                }
            }
            memory.write(storage,bytes);
            return finish(1);
        }
        if(name=="NtGdiEngGradientFill"){
            const auto gradient=gdi_gradient_read(memory,arg(3),d(4),arg(5),d(6),d(9));
            if(!gradient)return fail(87);
            if(gradient->meshes.empty())return finish(1);
            auto clipped=surface_bounds;
            if(const auto clip=arg(1);clip){
                const auto view=gdi_driver_clip_view(memory,clip);
                if(!view.supported())return fail(50);
                if(view.complexity==GdiDriverClipView::rect)gdi_driver_intersect(clipped,view.bounds);
            }
            if(const auto extents=arg(7);extents){
                GuiRect bounds{};
                memory.read(GuestAddress{extents},{reinterpret_cast<std::uint8_t*>(bounds.data()),sizeof(bounds)});
                gdi_driver_intersect(clipped,bounds);
            }
            if(gui_rect_empty(clipped))return finish(1);
            const auto low_depth=dst.bits_per_pixel<=16;
            std::array<std::int32_t,2> dither_origin{};
            if(low_depth && arg(8))memory.read(GuestAddress{arg(8)},
                {reinterpret_cast<std::uint8_t*>(dither_origin.data()),sizeof(dither_origin)});
            bool explicit_xlate=false;
            GdiDriverBlitXlate translation;
            if(const auto xlate=arg(2);xlate){
                const auto view=gdi_driver_xlate_view(memory,xlate);
                if(view.requires_driver())return fail(50);
                explicit_xlate=true;
                if(!view.identity()){
                    if(view.table())translation.table=view.read_table(memory,xlate,bits);
                    else if(const auto direct=view.direct();direct)translation.direct=direct;
                    else if(low_depth && view.source==GdiDriverPaletteMode::rgb &&
                            (view.destination==GdiDriverPaletteMode::indexed || view.destination==GdiDriverPaletteMode::bitfields))
                        explicit_xlate=false;
                    else return fail(50);
                }
            }
            if(!flush_gdi_batch(memory))return finish(0);
            const auto size=std::size_t{dst.stride}*dst.height;
            const GuestAddress storage{dst.dib_address};
            memory.check(storage,size,Access::Read);
            memory.check(storage,size,Access::Write);
            if(!explicit_xlate && !low_depth)if(const auto raster=raster_for_target(memory,0,destination,false)){
                const GuiDc device;
                gdi_gradient_raster(*gradient,gui_identity,clipped,[&](const GdiGradientPatch& patch){gdi_gradient_blit(*raster,patch,device);});
                dst.pixels=std::move(raster->snapshot().pixels);
                export_dib_bitmap(memory,destination);
                return finish(1);
            }
            // 先在客體位元的副本繪製，避免後段網格的 XLATE 索引錯誤留下部分繪製。
            std::vector<std::uint8_t> bytes(size);
            memory.read(storage,bytes);
            const GdiDriverColor codec(dst);
            const auto alpha_mask=dst.dib_masks[3];
            gdi_gradient_raster(*gradient,gui_identity,clipped,[&](const GdiGradientPatch& patch){
                auto pixel=patch.pixels.begin();
                for(auto y=patch.bounds[1];y<patch.bounds[3];++y){
                    const auto offset=gdi_driver_row(dst,static_cast<std::uint32_t>(y)).value-storage.value;
                    auto row=std::span(bytes).subspan(offset,dst.stride);
                    for(auto x=patch.bounds[0];x<patch.bounds[2];++x,++pixel){
                        if(!*pixel)continue;
                        const auto column=static_cast<std::uint32_t>(x),old=gdi_packed_pixel(row,column,dst.bits_per_pixel);
                        std::uint32_t color;
                        if(explicit_xlate)color=translation.translate(*pixel&0xffffffU);
                        else if(low_depth)color=gdi_driver_dither(dst,codec,*pixel,old,gdi_driver_dither_rank(x,y,dither_origin));
                        else color=codec.encode(*pixel,old,true);
                        gdi_set_packed_pixel(row,column,dst.bits_per_pixel,(color&~alpha_mask)|(old&alpha_mask));
                    }
                }
            });
            memory.write(storage,bytes);
            return finish(1);
        }
        const bool paint=name=="NtGdiEngPaint",fill_path=name=="NtGdiEngFillPath",draw_line=name=="NtGdiEngLineTo";
        if(paint || fill_path || draw_line || stroke){
            const auto mix=stroke_fill?13U:d(stroke?7:draw_line?8:fill_path?5:4);
            const auto rop2=mix&255U;
            const auto fill_rop=stroke_fill?d(8)&255U:13U;
            if(rop2<1 || rop2>16 || (stroke_fill && (fill_rop<1 || fill_rop>16)))return fail(87);
            const auto brush=arg(stroke?4:fill_path?3:2),fill_brush=stroke_fill?arg(6):0;
            if(!brush || (stroke_fill && !fill_brush))return fail(87);
            const auto pattern=static_cast<std::uint32_t>(memory.load(GuestAddress{brush},32));
            const auto fill_pattern=stroke_fill?static_cast<std::uint32_t>(memory.load(GuestAddress{fill_brush},32)):0U;
            if(pattern==UINT32_MAX || fill_pattern==UINT32_MAX)return stroke?finish(0):fail(50);
            auto box=surface_bounds;
            const auto view=gdi_driver_clip_view(memory,arg((stroke || fill_path)?2:1));
            if(!view.supported())return stroke?finish(0):fail(50);
            if(view.complexity==GdiDriverClipView::rect)gdi_driver_intersect(box,view.bounds);
            GuiRect rectangle{};
            if(fill_path || stroke){
                const auto path=surfaces->paths.find(arg(1));
                const auto generation=runtime_.heap_generations.find(arg(1));
                if(path==surfaces->paths.end() || generation==runtime_.heap_generations.end() ||
                   path->second.generation!=generation->second)return fail(6);
                // 目前可取得的 PATHOBJ 為整數矩形，兩種填滿規則覆蓋範圍相同。
                rectangle=path->second.fixed_bounds;
                for(auto& coordinate:rectangle)coordinate/=16;
                if(fill_path)gdi_driver_intersect(box,rectangle);
            }

            GuiRegion outline,interior;
            std::uint64_t style_address=0;
            std::uint32_t style_state=0;
            if(stroke){
                const auto attributes=arg(stroke_fill?5:6);
                GdiDriverLineAttrs attrs;
                if(!attrs.read(memory,attributes,bits))return fail(87);
                if(attrs.is_geometric()){
                    if(arg(3))return finish(0); // 不透明的 XFORMOBJ 需由提供者解析。
                    if(rop2!=11)outline=gdi_driver_geometric_stroke(rectangle,box,attrs);
                }else{
                    const auto phase=gdi_driver_cosmetic_edges(rectangle,box,attrs,[&](const GdiDriverCosmeticEdge& edge){
                        if(rop2!=11)gdi_driver_append_cosmetic(edge,attrs,outline);
                    });
                    if(!attrs.stops.empty()){
                        style_address=attributes+24U+bits/8U;
                        style_state=attrs.pack(phase);
                        memory.check(GuestAddress{style_address},4,Access::Write);
                    }
                    // 寬線的平行掃描列在轉角可以重疊。同一像素只套用一次 ROP2。
                    outline=gui_region_combine(outline,{},2);
                }
                if(stroke_fill && fill_rop!=11){
                    gdi_driver_intersect(rectangle,box);
                    if(!gui_rect_empty(rectangle))interior=gui_region_combine({rectangle},outline,4);
                }
            }else if(!gui_rect_empty(box) && rop2!=11){
                const auto signed_arg=[&](unsigned index){return std::bit_cast<std::int32_t>(d(index));};
                outline=draw_line?gdi_driver_line({signed_arg(3),signed_arg(4)},{signed_arg(5),signed_arg(6)},box):GuiRegion{box};
            }

            struct PaintPass {
                const GuiRegion& runs;
                std::uint32_t rop2,pattern,zeros,ones;
                bool exact_metal(unsigned depth) const {return depth==24 || (depth==32 && !((zeros|ones)&0xff000000U));}
            };
            const auto pass=[](const GuiRegion& runs,std::uint32_t rop2,std::uint32_t pattern){
                // ROP2 的每個 P,D 位元對，在 ROP3 中複製成兩個與來源無關的位元。
                const auto binary=rop2-1;
                const auto ternary=(binary&3U)*5U+((binary>>2)*5U<<4);
                return PaintPass{runs,rop2,pattern,gdi_driver_rop(ternary,pattern,0,0),gdi_driver_rop(ternary,pattern,0,UINT32_MAX)};
            };
            const auto finish_paint=[&]{
                if(style_address)memory.store(GuestAddress{style_address},32,style_state);
                return finish(1);
            };
            const auto count=outline.size()+interior.size();
            if(!count)return finish_paint();
            if(!flush_gdi_batch(memory))return fail(31);
            const auto bytes=std::uint64_t{dst.stride}*dst.height;
            memory.check(GuestAddress{dst.dib_address},bytes,Access::Read);
            memory.check(GuestAddress{dst.dib_address},bytes,Access::Write);
            const std::array passes{pass(interior,fill_rop,fill_pattern),pass(outline,rop2,pattern)};
            // 32 位元 Metal 填色清除高位元組。需要其他高位元結果的繪製直接處理原始像素。
            if(count<=32 && std::ranges::all_of(passes,[&](const auto& op){return op.runs.empty() || op.exact_metal(dst.bits_per_pixel);})){
                if(const auto output=raster_for_target(memory,0,destination,false)){
                    for(const auto& op:passes){
                        GuiDraw draw;draw.kind=GuiDraw::Kind::Fill;draw.rop2=op.rop2;
                        draw.color=DibPixelCodec(dst.dib_masks).decode(op.pattern);
                        for(const auto& run:op.runs){
                            draw.x=run[0];draw.y=run[1];draw.right=run[2];draw.bottom=run[3];
                            output->draw(draw);
                        }
                    }
                    dst.pixels=std::move(output->snapshot().pixels);
                    export_dib_bitmap(memory,destination);
                    return finish_paint();
                }
            }
            std::vector<std::uint8_t> row(dst.stride);
            for(const auto& op:passes){
                const auto mask=op.ones^op.zeros;
                for(const auto& run:op.runs)for(auto y=run[1];y<run[3];++y){
                    const auto address=gdi_driver_row(dst,static_cast<std::uint32_t>(y));
                    memory.read(address,row);
                    for(auto x=run[0];x<run[2];++x){
                        const auto column=static_cast<std::uint32_t>(x);
                        const auto old=gdi_packed_pixel(row,column,dst.bits_per_pixel);
                        gdi_set_packed_pixel(row,column,dst.bits_per_pixel,(old&mask)^op.zeros);
                    }
                    memory.write(address,row);
                }
            }
            return finish_paint();
        }

        const bool erasing=name=="NtGdiEngEraseSurface",bitblt=name=="NtGdiEngBitBlt";
        const bool stretch_rop=name=="NtGdiEngStretchBltROP",stretch=stretch_rop || name=="NtGdiEngStretchBlt";
        const bool rop=bitblt || stretch;
        const bool transparent=name=="NtGdiEngTransparentBlt",alpha=name=="NtGdiEngAlphaBlend";
        const bool scaled=stretch || transparent || alpha;
        const auto rop4=bitblt || stretch_rop?d(stretch_rop?12:10):stretch && arg(2)?0xaaccU:0xccccU;
        const auto foreground=rop4&255U,background=(rop4>>8)&255U;
        const auto mode=stretch?d(10):3U;
        if(mode<1 || mode>4)return fail(87);
        const auto reads_source=[](std::uint32_t op){return ((op^(op>>2))&0x33U)!=0;};
        const auto reads_pattern=[](std::uint32_t op){return ((op^(op>>4))&15U)!=0;};
        const bool uses_source=!erasing && (reads_source(foreground) || reads_source(background));
        const auto source=uses_source?locked_handle(arg(1)):0;
        if(uses_source && !source)return fail(6);
        const auto mask_handle=foreground!=background?locked_handle(arg(2)):0;
        if(foreground!=background && !mask_handle)return fail(arg(2)?6U:50U); // 沒有表面的隱含筆刷遮罩須由驅動程式提供。
        const auto* mask=mask_handle?&gui_.bitmaps.at(mask_handle):nullptr;
        if(mask && mask->bits_per_pixel!=1)return fail(87);
        std::uint32_t pattern=0;
        if(rop && (reads_pattern(foreground) || reads_pattern(background))){
            const auto brush=arg(stretch_rop?11:8);
            if(!brush)return fail(87);
            pattern=static_cast<std::uint32_t>(memory.load(GuestAddress{brush},32));
            if(pattern==UINT32_MAX)return fail(50); // 需要 BRUSHOBJ 的驅動程式圖樣實現。
        }
        const auto rect_at=arg(stretch?7:bitblt?5:erasing?1:4);
        const auto source_at=uses_source || (stretch && mask)?arg(stretch?8:bitblt?6:5):0;
        const auto mask_at=mask?arg(stretch?9:7):0;
        if(!rect_at || ((uses_source || (stretch && mask)) && !source_at) || (mask && !mask_at))return fail(87);
        const auto coordinate=[&](std::uint64_t address){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{address},32)));};
        const auto rectangle=[&](std::uint64_t address){return GuiRect{coordinate(address),coordinate(address+4),coordinate(address+8),coordinate(address+12)};};
        const auto initial=rectangle(rect_at);
        auto box=initial;
        if(stretch)for(unsigned axis=0;axis<2;++axis)if(box[axis]>box[axis+2])std::swap(box[axis],box[axis+2]);
        if(gui_rect_empty(box))return fail(87);
        gdi_driver_intersect(box,surface_bounds);
        if(const auto clip=erasing?0:arg(rop?3:2);clip){
            const auto view=gdi_driver_clip_view(memory,clip);
            if(!view.supported())return fail(50);
            if(view.complexity==GdiDriverClipView::rect)gdi_driver_intersect(box,view.bounds);
        }
        if(gui_rect_empty(box))return finish(1);

        const auto* src=uses_source?&gui_.bitmaps.at(source):nullptr;
        GuiRect source_box{},mask_box{};
        const auto offset_from_destination=[&](std::uint64_t point){
            return std::array{std::int64_t{coordinate(point)}-initial[0],std::int64_t{coordinate(point+4)}-initial[1]};
        };
        if(src && !scaled){
            const auto source_offset=offset_from_destination(source_at);
            const std::array extent{src->width,src->height};
            for(unsigned axis=0;axis<2;++axis){
                const auto left=std::max<std::int64_t>(box[axis],-source_offset[axis]);
                const auto right=std::min<std::int64_t>(box[axis+2],static_cast<std::int64_t>(extent[axis])-source_offset[axis]);
                if(left>=right)return finish(1);
                box[axis]=static_cast<std::int32_t>(left);box[axis+2]=static_cast<std::int32_t>(right);
                source_box[axis]=static_cast<std::int32_t>(left+source_offset[axis]);
                source_box[axis+2]=static_cast<std::int32_t>(right+source_offset[axis]);
            }
        }
        if(scaled && source_at){
            source_box=rectangle(source_at);
            if(gui_rect_empty(source_box) || source_box[0]<0 || source_box[1]<0 ||
               (src && (static_cast<std::uint32_t>(source_box[2])>src->width || static_cast<std::uint32_t>(source_box[3])>src->height)))return fail(87);
        }
        if(mask){
            const std::array extent{mask->width,mask->height};
            const std::array origin{coordinate(mask_at),coordinate(mask_at+4)};
            for(unsigned axis=0;axis<2;++axis){
                // Stretch 的遮罩以來源為單位，BitBlt 的遮罩則以目的矩形為單位。
                const auto left=stretch?std::int64_t{origin[axis]}:std::int64_t{origin[axis]}+box[axis]-initial[axis];
                const auto length=stretch?source_box[axis+2]-source_box[axis]:box[axis+2]-box[axis];
                const auto right=left+length;
                if(left<0 || right>extent[axis])return fail(87);
                mask_box[axis]=static_cast<std::int32_t>(left);mask_box[axis+2]=static_cast<std::int32_t>(right);
            }
        }
        std::uint32_t blend=UINT32_MAX,transparent_color=0;
        if(transparent){
            if(d(7))return fail(87);
            transparent_color=d(6);
        }
        if(alpha){
            if(!arg(6))return fail(87);
            blend=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(6)},32));
            if((blend&0xfe00ffffU) || ((blend&0x01000000U) && src->bits_per_pixel!=32))return fail(87);
            if(source==destination && source_box[0]<initial[2] && source_box[1]<initial[3] &&
               source_box[2]>initial[0] && source_box[3]>initial[1])return fail(87);
            if(!(blend&0x00ff0000U))return finish(1);
        }
        GdiDriverColorAdjustment adjustment;
        if(stretch && src && mode==4)if(const auto error=adjustment.read(memory,arg(5));error)return fail(error);
        GdiDriverBlitXlate translation;
        if(src){
            if(const auto error=translation.read(memory,arg(rop?4:3),bits,src->bits_per_pixel,dst.bits_per_pixel);error)return fail(error);
            if(!alpha && !(stretch && mode==4) && translation.identity() && src->bits_per_pixel!=dst.bits_per_pixel)return fail(87);
        }

        if(!flush_gdi_batch(memory))return finish(0);
        const auto size_of=[](const GuiBitmap& bitmap){return std::uint64_t{bitmap.stride}*bitmap.height;};
        memory.check(GuestAddress{dst.dib_address},size_of(dst),Access::Read);
        memory.check(GuestAddress{dst.dib_address},size_of(dst),Access::Write);
        if(src)memory.check(GuestAddress{src->dib_address},size_of(*src),Access::Read);
        if(mask)memory.check(GuestAddress{mask->dib_address},size_of(*mask),Access::Read);
        const auto& mapping_box=scaled?initial:box;
        const bool raster_coordinates=std::all_of(mapping_box.begin(),mapping_box.end(),[](std::int32_t v){return v>=-65536 && v<=65536;});
        std::array<bool,2> reduce{},expand{};
        if(stretch && src)for(unsigned axis=0;axis<2;++axis){
            const auto target=std::abs(std::int64_t{initial[axis+2]}-initial[axis]);
            const auto input=source_box[axis+2]-source_box[axis];
            reduce[axis]=input>target;
            expand[axis]=input<target;
        }
        const bool shrinking=reduce[0] || reduce[1],growing=expand[0] || expand[1];
        const bool raster_stretch=stretch && src && raster_coordinates && (mode==4?
            (dst.bits_per_pixel>=24 && src->bits_per_pixel>=24 && adjustment.neutral() && (shrinking || !growing)):
            (dst.bits_per_pixel==32 && (mode==3 || !shrinking || !growing)));
        const bool per_pixel=alpha && (blend&0x01000000U);
        const auto constant=(blend>>16)&255U;
        // 既有 Metal 混合可處理等價情形。其餘走 Winddi 的逐通道捨入，保留 32 位元目的 alpha。
        const bool raster_alpha=alpha && raster_coordinates && (per_pixel?constant==255:src->bits_per_pixel!=32 || dst.bits_per_pixel!=32);
        if(src && !mask && !transparent && foreground==0xccU && translation.identity() &&
           (stretch?raster_stretch:alpha?raster_alpha:dst.bits_per_pixel==32)){
            auto input=raster_for_target(memory,0,source,false);
            auto output=raster_for_target(memory,0,destination,false);
            if(input && output){
                GuiDc dc;dc.stretch_mode=mode;dc.clipped=true;dc.clip=box;
                output->blit(*input,mapping_box,source_box,dc,blend);
                dst.pixels=std::move(output->snapshot().pixels);
                export_dib_bitmap(memory,destination);
                return finish(1);
            }
        }

        // 來源及遮罩先取樣，避免重疊繪製覆寫後續仍需使用的像素。
        const auto columns=static_cast<std::uint32_t>(box[2]-box[0]);
        const auto rows=static_cast<std::uint32_t>(box[3]-box[1]);
        const auto x=static_cast<std::uint32_t>(box[0]),y=static_cast<std::uint32_t>(box[1]);
        const bool filtering=stretch && src && (mode==4 || (mode!=3 && shrinking));
        const auto copy=!src?std::vector<std::uint32_t>{}:filtering?
            gdi_filter_stretch(memory,*src,dst,box,mapping_box,source_box,mode,translation,adjustment):
            gdi_sample_pixels(memory,*src,box,mapping_box,source_box);
        const auto mask_pixels=mask?gdi_sample_pixels(memory,*mask,box,stretch?initial:box,mask_box):std::vector<std::uint32_t>{};
        if(!filtering && !translation.table.empty() && std::any_of(copy.begin(),copy.end(),[&](std::uint32_t value){
            return !translation.accepts(value) && !(transparent && value==transparent_color);
        }))return fail(87);
        const auto erase_pixel=erasing?d(2):0;
        const GdiDriverColor source_colors(src?*src:dst),destination_colors(dst);
        std::vector<std::uint8_t> row(dst.stride);
        for(std::uint32_t i=0;i<rows;++i){
            const auto address=gdi_driver_row(dst,y+i);
            memory.read(address,row);
            for(std::uint32_t j=0;j<columns;++j){
                const auto index=std::size_t{i}*columns+j;
                const auto raw=src?copy[index]:0;
                if(transparent && raw==transparent_color)continue;
                const auto translated=filtering?raw:translation.translate(raw);
                auto pixel=erasing?erase_pixel:translated;
                if(rop || alpha){
                    const auto old=gdi_packed_pixel(row,x+j,dst.bits_per_pixel);
                    if(rop)pixel=gdi_driver_rop(mask && !mask_pixels[index]?background:foreground,pattern,translated,old);
                    else{
                        const auto original=source_colors.decode(raw);
                        const auto color=translation.identity()?original:(destination_colors.decode(translated)&0xffffffU)|(original&0xff000000U);
                        const auto blended=gdi_driver_alpha(color,destination_colors.decode(old),constant,per_pixel);
                        pixel=destination_colors.encode(blended,old,true);
                    }
                }
                gdi_set_packed_pixel(row,x+j,dst.bits_per_pixel,pixel);
            }
            memory.write(address,row);
        }
        return finish(1);
    }catch(const MemoryFault&){return fail(998);}
     catch(const std::bad_alloc&){return fail(8);}
     catch(const std::invalid_argument&){return fail(87);}
     catch(const std::length_error&){return fail(8);}
     catch(const std::domain_error&){return fail(50);}
     catch(const std::runtime_error&){return fail(31);}
}
