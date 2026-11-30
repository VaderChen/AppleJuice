                auto constants=get(table->helper_refs[1],Kind::Blob);
                auto bytes=constants->mapped?read(constants->mapped,constants->pixels.size()):constants->pixels;
                if(name=="SetDefaults")bytes=d3dx9::texture_defaults(data);
                else{
                    const unsigned id=lookup(arg(1));require(id!=UINT32_MAX);
                    const auto& c=data.nodes[id];
                    const bool matrix=name.find("Matrix")!=name.npos,vector=name.find("Vector")!=name.npos;
                    const bool transpose=name.find("Transpose")!=name.npos,pointers=name.find("Pointer")!=name.npos;
                    const bool array=name.ends_with("Array"),raw=name=="SetValue";
                    const unsigned block=matrix || vector?c.rows*c.columns:1;
                    require(!(matrix || vector) || (block && c.members.empty()));
                    const unsigned count=raw?std::min(c.bytes,u(3))/4:
                        static_cast<unsigned>(std::min<uint64_t>(c.bytes/4,uint64_t(block)*(array?u(3):1)));
                    const bool indirect=raw || array || matrix || vector;
                    require(!indirect || !count || arg(2));
                    unsigned cursor=0;
                    d3dx9::texture_values(data,id,bytes,cursor,count,[&](unsigned i,unsigned type,unsigned row,unsigned col){
                        unsigned value;
                        if(matrix){
                            const auto elem=i/block;
                            const auto base=pointers?memory.load(GuestAddress{arg(2)+elem*ps},pb):arg(2)+elem*64;
                            require(base);
                            value=static_cast<unsigned>(memory.load(GuestAddress{base+4*(transpose?col*4+row:row*4+col)},32));
                        }else if(indirect){
                            const auto offset=vector?16*(i/block)+4*(i%block):4*i;
                            require(!vector || i%block<4);
                            value=static_cast<unsigned>(memory.load(GuestAddress{arg(2)+offset},32));
                        }else value=name=="SetFloat"?bits(scalar_arg(2)):u(2);
                        const bool floating=matrix || vector || name.starts_with("SetFloat") || (raw && type==3);
                        const bool boolean=name.starts_with("SetBool") || (raw && type==1);
                        const double n=floating?double(real(value)):boolean?double(value!=0):double(static_cast<int32_t>(value));
                        return static_cast<float>(type==1?double(n!=0):type==2?std::trunc(n):n);
                    });
                }
                if(constants->mapped)memory.write(GuestAddress{constants->mapped},bytes);
                constants->pixels=std::move(bytes);
