#include <metal_stdlib>
using namespace metal;
constant bool gl_multitexture [[function_constant(0)]];
constant bool gl_flat_shading [[function_constant(1)]];
constant bool gl_clamp_vertex [[function_constant(2)]];
constant bool gl_clamp_fragment [[function_constant(3)]];
constant bool gl_clamp_output [[function_constant(4)]];
constant bool gl_fixed_sample_mask [[function_constant(5)]];
#define GL_FIXED_MASK_ARG constant uint& sample_mask [[buffer(7),function_constant(gl_fixed_sample_mask)]]
#define GL_FIXED_MASK_FIELD uint mask [[sample_mask,function_constant(gl_fixed_sample_mask)]]

struct V {
 float4 position,color,texcoord,normal,ambient,diffuse,specular,emission,shininess,secondaryFog;
 float4 extraTexCoords[7];
};
struct Light {float4 ambient,diffuse,specular,position,direction,spot,attenuation;};
struct Material {float4 ambient,diffuse,specular,emission,shininess,indexes;};
float3 unit_vector(float3 v){float n=length(v);return n>0?v/n:float3(0);}
static float4 gl_vertex_lighting(float3 n,float4 eye,constant Light* lights,constant float4& flags,
                                float4 ambient,float4 diffuse_color,float4 specular_color,float4 emission,
                                float shininess,thread float4& secondary){
 if(flags.y!=0)n=unit_vector(n);
 // lights[8] 為光照模型：ambient＝全域環境光，spot.x＝區域觀察者，spot.z＝分離鏡面色。
 constant Light& model=lights[8];
 float3 viewer=model.spot.x!=0 && eye.w!=0?unit_vector(-eye.xyz/eye.w):float3(0,0,1);
 float3 color=emission.rgb+model.ambient.rgb*ambient.rgb,specular_sum=float3(0);
 for(uint i=0;i<8;++i){if(!(uint(flags.z)&(1u<<i)))continue;
  constant Light& light=lights[i];float3 delta=light.position.w==0?light.position.xyz:light.position.xyz/light.position.w-eye.xyz/eye.w;
  float distance=length(delta);float3 direction=unit_vector(delta);float attenuation=1;
  if(light.position.w!=0)attenuation=1/(light.attenuation.x+light.attenuation.y*distance+light.attenuation.z*distance*distance);
  if(light.spot.z!=180){float cosine=dot(-direction,unit_vector(light.direction.xyz));
   attenuation*=cosine<light.spot.y?0:pow(max(cosine,0.0f),light.spot.x);}
  float diffuse=max(dot(n,direction),0.0f);
  float specular=diffuse>0?pow(max(dot(n,unit_vector(direction+viewer)),0.0f),shininess):0;
  color+=attenuation*(ambient.rgb*light.ambient.rgb+diffuse*diffuse_color.rgb*light.diffuse.rgb);
  specular_sum+=attenuation*specular*specular_color.rgb*light.specular.rgb;
 }
 if(model.spot.z!=0)secondary=float4(specular_sum,0);else color+=specular_sum;
 return float4(color,diffuse_color.a);
}
// stipple：點畫線的主軸像素計數（不做透視內插）。
#define GL_EXTRA_VARYINGS  float4 tc1 [[user(gl_texcoord1),function_constant(gl_multitexture)]]; \
 float4 tc2 [[user(gl_texcoord2),function_constant(gl_multitexture)]]; \
 float4 tc3 [[user(gl_texcoord3),function_constant(gl_multitexture)]]; \
 float4 tc4 [[user(gl_texcoord4),function_constant(gl_multitexture)]]; \
 float4 tc5 [[user(gl_texcoord5),function_constant(gl_multitexture)]]; \
 float4 tc6 [[user(gl_texcoord6),function_constant(gl_multitexture)]]; \
 float4 tc7 [[user(gl_texcoord7),function_constant(gl_multitexture)]];
#define GL_FLAT_VARYINGS float4 flat_color [[flat,function_constant(gl_flat_shading)]]; \
 float4 flat_secondary [[flat,function_constant(gl_flat_shading)]];
struct O {float4 position [[position]];float4 color;float4 texcoord;float4 secondary;float eyeZ;float point [[point_size]];float stipple [[center_no_perspective]];GL_EXTRA_VARYINGS GL_FLAT_VARYINGS};
// vertex_main 另帶 8 個使用者剪裁距離；片段函式沿用 O，多出的成員只供光柵化裁切。
struct ClipO {float4 position [[position]];float4 color;float4 texcoord;float4 secondary;float eyeZ;float point [[point_size]];float stipple [[center_no_perspective]];float clip [[clip_distance]] [8];GL_EXTRA_VARYINGS GL_FLAT_VARYINGS};
static ClipO gl_fixed_vertex(const device V& input,constant float4x4& m,constant float4x4& model,
                             constant float4x4& normal,constant Light* lights,constant float4& flags,
                             constant float4* pointState,constant float4* clipPlanes){
 ClipO o;
 const float4 eye=model*input.position;
 // glClipPlane 的眼座標平面；未啟用的平面距離固定為 1。
 const uint mask=uint(clipPlanes[8].x);
 for(uint i=0;i<8;++i)o.clip[i]=(mask&(1u<<i))?dot(clipPlanes[i],eye):1.0f;
 const uint modes=uint(flags.w);
 o.eyeZ=(modes&1u)?input.secondaryFog.w:eye.z;
 o.secondary=float4(0);
 if(flags.x!=0){
  const float3 n=(normal*float4(input.normal.xyz,0)).xyz;
  o.color=gl_vertex_lighting(n,eye,lights,flags,input.ambient,input.diffuse,input.specular,input.emission,
                             input.shininess.x,o.secondary);
 }else{
  o.color=input.color;
  if(modes&2u)o.secondary=float4(input.secondaryFog.rgb,0);
 }
 if(gl_clamp_vertex){o.color=saturate(o.color);o.secondary=saturate(o.secondary);}
 if(gl_flat_shading){o.flat_color=o.color;o.flat_secondary=o.secondary;}
 o.position=m*input.position;
 if(modes&4u)o.position.y=-o.position.y;
 if(!(modes&8u))o.position.z=(o.position.z+o.position.w)*0.5;
 o.texcoord=input.texcoord;o.point=1.0f;o.stipple=input.shininess.y;
 if(gl_multitexture){
  o.tc1=input.extraTexCoords[0];
  o.tc2=input.extraTexCoords[1];
  o.tc3=input.extraTexCoords[2];
  o.tc4=input.extraTexCoords[3];
  o.tc5=input.extraTexCoords[4];
  o.tc6=input.extraTexCoords[5];
  o.tc7=input.extraTexCoords[6];
 }
 const uint pointFlags=uint(pointState[1].w);
 if(pointFlags&1u){
  const float d=eye.w!=0.0f?length(eye.xyz)/abs(eye.w):length(eye.xyz);
  const float3 coefficients=pointState[1].xyz;
  const float attenuation=max(coefficients.x+d*(coefficients.y+d*coefficients.z),1.0e-20f);
  const float size=pointState[0].x*rsqrt(attenuation);
  const float supported=clamp(min(max(size,pointState[0].y),pointState[0].z),1.0f,64.0f);
  o.point=(pointFlags&2u)?supported:floor(supported+0.5f);
  if(pointFlags&4u){
   // 保留圓形直徑，Metal 點的方形覆蓋向外加一像素供邊界抗鋸齒。
   o.stipple=o.point;
   o.point=min(o.point+1.0f,64.0f);
  }
 }
 return o;
}
vertex ClipO vertex_main(const device V* v [[buffer(0)]],constant float4x4& m [[buffer(1)]],constant float4x4& model [[buffer(2)]],constant float4x4& normal [[buffer(3)]],constant Light* lights [[buffer(4)]],constant float4& flags [[buffer(5)]],constant float4* pointState [[buffer(6)]],constant float4* clipPlanes [[buffer(7)]],uint id [[vertex_id]]){
 return gl_fixed_vertex(v[id],m,model,normal,lights,flags,pointState,clipPlanes);
}
// 片段階段的固定介面與 GLSL 的 glsl_fixed_vertex_interface 共用位置。
#define GL_LEGACY_VARYINGS \
 float4 front [[user(locn0)]],back [[user(locn1)]],frontSecondary [[user(locn2)]],backSecondary [[user(locn3)]]; \
 float fog [[user(locn4)]]; \
 float4 tc0 [[user(locn5)]],tc1 [[user(locn6)]],tc2 [[user(locn7)]],tc3 [[user(locn8)]]; \
 float4 tc4 [[user(locn9)]],tc5 [[user(locn10)]],tc6 [[user(locn11)]],tc7 [[user(locn12)]]; \
 float4 frontFlat [[user(locn13),flat]],backFlat [[user(locn14),flat]]; \
 float4 frontSecondaryFlat [[user(locn15),flat]],backSecondaryFlat [[user(locn16),flat]];
struct LegacyVertexOut {float4 position [[position]];float point [[point_size]];float clip [[clip_distance]] [8];GL_LEGACY_VARYINGS};
struct LegacyFragmentIn {float4 position [[position]];GL_LEGACY_VARYINGS};
static void gl_legacy_varyings(thread LegacyVertexOut& o,const device V& input){
 o.frontFlat=o.front;o.backFlat=o.back;o.frontSecondaryFlat=o.frontSecondary;o.backSecondaryFlat=o.backSecondary;
 o.tc0=input.texcoord;o.tc1=input.extraTexCoords[0];o.tc2=input.extraTexCoords[1];o.tc3=input.extraTexCoords[2];
 o.tc4=input.extraTexCoords[3];o.tc5=input.extraTexCoords[4];o.tc6=input.extraTexCoords[5];o.tc7=input.extraTexCoords[6];
}
vertex LegacyVertexOut legacy_vertex_main(const device V* vertices [[buffer(0)]],constant float4x4& m [[buffer(1)]],
 constant float4x4& model [[buffer(2)]],constant float4x4& normal [[buffer(3)]],constant Light* lights [[buffer(4)]],
 constant float4& flags [[buffer(5)]],constant float4* pointState [[buffer(6)]],constant float4* clipPlanes [[buffer(7)]],
 const device Material* backMaterials [[buffer(8)]],uint id [[vertex_id]]){
 const device V& input=vertices[id];
 const ClipO fixed=gl_fixed_vertex(input,m,model,normal,lights,flags,pointState,clipPlanes);
 LegacyVertexOut o;
 o.position=fixed.position;o.point=fixed.point;
 for(uint i=0;i<8;++i)o.clip[i]=fixed.clip[i];
 o.front=fixed.color;o.back=o.front;
 // GL_COLOR_SUM 控制固定片段運算，片段著色器仍可讀取未相加的次色。
 o.frontSecondary=float4(flags.x!=0?fixed.secondary.rgb:input.secondaryFog.rgb,1.0f);
 if(gl_clamp_vertex)o.frontSecondary=saturate(o.frontSecondary);
 o.backSecondary=o.frontSecondary;
 if(flags.x!=0 && lights[8].spot.y!=0){
  const device Material& material=backMaterials[id];
  const float3 n=-(normal*float4(input.normal.xyz,0)).xyz;
  o.backSecondary=float4(0);
  o.back=gl_vertex_lighting(n,model*input.position,lights,flags,material.ambient,material.diffuse,
                            material.specular,material.emission,material.shininess.x,o.backSecondary);
  o.backSecondary.a=1.0f;
  if(gl_clamp_vertex){o.back=saturate(o.back);o.backSecondary=saturate(o.backSecondary);}
 }
 o.fog=fixed.eyeZ;
 gl_legacy_varyings(o,input);
 return o;
}
// 每個像素群組在 GPU 產生一對三角形。像素色彩或視窗深度進入原片段著色器。
vertex LegacyVertexOut legacy_pixel_vertex(const device V& raster [[buffer(0)]],constant float4* params [[buffer(1)]],
 texture2d<float,access::read> image [[texture(0)]],uint corner [[vertex_id]],uint group [[instance_id]]){
 const uint width=image.get_width();
 const uint2 texel(group%width,group/width);
 const float2 a=params[0].xy+float2(texel)*params[0].zw;
 const float2 b=params[0].xy+float2(texel+1u)*params[0].zw;
 float2 lo=min(a,b),hi=max(a,b);
 const uint flags=uint(params[1].w);
 if(!(flags&2u)){
  // 單樣本按像素中心判定，左下邊包含而右上邊排除。
  lo=ceil(lo-0.5f);hi=ceil(hi-0.5f);
 }
 const float2 corners[6]={float2(0,0),float2(1,0),float2(1,1),float2(0,0),float2(1,1),float2(0,1)};
 const float2 window=mix(lo,hi,corners[corner]);
 const float4 pixel=image.read(texel);
 const bool depth=params[1].z==2.0f;
 const float w=raster.position.w;
 LegacyVertexOut o;
 o.position=float4((2.0f*window/params[1].xy-1.0f)*w,
                   depth?pixel.r*w:(raster.position.z+w)*0.5f,w);
 if(flags&1u)o.position.y=-o.position.y;
 o.point=1.0f;
 for(uint i=0;i<8;++i)o.clip[i]=1.0f;
 o.front=depth?raster.color:pixel;o.back=o.front;
 o.frontSecondary=float4(raster.secondaryFog.rgb,1.0f);o.backSecondary=o.frontSecondary;
 o.fog=raster.secondaryFog.w;
 gl_legacy_varyings(o,raster);
 return o;
}
float4 d3d_texture_argument(uint selector,float4 diffuse,float4 texture,float4 factor){float4 value=(selector&15)==2?texture:(selector&15)==3?factor:diffuse;if(selector&32)value=value.aaaa;if(selector&16)value=1-value;return value;}
struct GlTextureStage {float4 color;uint4 state;};
#define GL_EXTRA_TEXTURE_ARGS \
 array<texture2d<float>,7> textures [[texture(3),function_constant(gl_multitexture)]], \
 array<texture3d<float>,7> volumes [[texture(10),function_constant(gl_multitexture)]], \
 array<sampler,7> samplers [[sampler(1),function_constant(gl_multitexture)]], \
 constant GlTextureStage* stages [[buffer(6),function_constant(gl_multitexture)]]

static float4 gl_texture_environment(float4 previous,float4 texel,constant GlTextureStage& stage){
 const uint mode=stage.state.y,components=stage.state.z;
 const bool rgb=components&1u,alpha=components&2u,intensity=components&4u;
 const float4 constant_color=gl_clamp_fragment?saturate(stage.color):stage.color;
 if(gl_clamp_fragment){previous=saturate(previous);texel=saturate(texel);}
 switch(mode){
 case 0x1e01u: // GL_REPLACE
  if(rgb)previous.rgb=texel.rgb;
  if(alpha)previous.a=texel.a;
  break;
 case 0x2101u: // GL_DECAL
  if(rgb)previous.rgb=alpha?mix(previous.rgb,texel.rgb,texel.a):texel.rgb;
  break;
 case 0xbe2u: // GL_BLEND
  if(rgb)previous.rgb=mix(previous.rgb,constant_color.rgb,texel.rgb);
  if(alpha)previous.a=intensity?mix(previous.a,constant_color.a,texel.a):previous.a*texel.a;
  break;
 case 0x104u: // GL_ADD
  if(rgb)previous.rgb+=texel.rgb;
  if(alpha)previous.a=intensity?previous.a+texel.a:previous.a*texel.a;
  break;
 default: // GL_MODULATE
  if(rgb)previous.rgb*=texel.rgb;
  if(alpha)previous.a*=texel.a;
  break;
 }
 return gl_clamp_fragment?saturate(previous):previous;
}

// 依貼圖單元編號把上一個階段的結果送入下一個階段。座標各自做透視除法。
static float4 gl_sample_texture_units(O in,float4 color,float2 point,float4 pointState,
 array<texture2d<float>,7> textures,array<texture3d<float>,7> volumes,array<sampler,7> samplers,
 constant GlTextureStage* stages){
 if(gl_multitexture){
  float4 coords[7]={in.tc1,in.tc2,in.tc3,in.tc4,in.tc5,in.tc6,in.tc7};
  for(uint i=0;i<7;++i){
   constant GlTextureStage& stage=stages[i];
   if(!stage.state.x)continue;
   float4 coord=coords[i];
   if(stage.state.w){
    const uint rMode=uint(pointState.w);
    const float r=rMode==0x2000u?coord.x:rMode==0x2002u?coord.z:0.0f;
    coord=float4(point.x,(uint(pointState.z)&2u)?1.0f-point.y:point.y,r,1.0f);
   }
   const float4 texel=stage.state.x==3?
       volumes[i].sample(samplers[i],coord.xyz/coord.w):
       textures[i].sample(samplers[i],coord.xy/coord.w);
   color=gl_texture_environment(color,texel,stage);
  }
 }
 return color;
}
// 固定管線片段處理；fragment_main 與 glDrawPixels／glCopyPixels 的影像變體共用。
static float4 fixed_fragment(O in,texture2d<float> tex,texture3d<float> volume,sampler sample,constant uint4& textureMode,constant float4* fog,constant float4* fixedState,constant uint* stipple,array<texture2d<float>,7> textures,array<texture3d<float>,7> volumes,array<sampler,7> samplers,
 constant GlTextureStage* stages,float2 point=float2(0),float coverage=1.0f,float alpha_scale=0.0f,bool alpha_to_one=false){
 // 多邊形點畫以 GL 視窗座標（左下原點）查 32×32 表；點畫線以計數除以 factor 的低 4 位元查 16 位元樣式。
 if(stipple[0]&1u){uint x=uint(in.position.x)&31u,y=uint(in.position.y);if(!(stipple[0]&4u))y=stipple[1]-1u-y;if(!((stipple[4+(y&31u)]>>x)&1u))discard_fragment();}
 if(stipple[0]&2u){uint counter=uint(floor(in.stipple/float(stipple[3])))&15u;if(!((stipple[2]>>counter)&1u))discard_fragment();}
 float4 primary=gl_flat_shading?in.flat_color:in.color;
 const float4 secondary=gl_flat_shading?in.flat_secondary:in.secondary;
 float4 color=primary;
 if(textureMode.x){float4 sampled=(textureMode.x&4u)?volume.sample(sample,in.texcoord.xyz/in.texcoord.w):(textureMode.x&1u)?tex.sample(sample,in.texcoord.xy/in.texcoord.w):float4(1);
  if(textureMode.w&0x80000000u){float4 c1=d3d_texture_argument(textureMode.w&63,primary,sampled,fixedState[0]),c2=d3d_texture_argument((textureMode.w>>6)&63,primary,sampled,fixedState[0]),a1=d3d_texture_argument((textureMode.w>>12)&63,primary,sampled,fixedState[0]),a2=d3d_texture_argument((textureMode.w>>18)&63,primary,sampled,fixedState[0]);color=float4(textureMode.y==2?c1.rgb:textureMode.y==3?c2.rgb:c1.rgb*c2.rgb,textureMode.z==2?a1.a:textureMode.z==3?a2.a:a1.a*a2.a);}
  else {
   const float4 environment=gl_clamp_fragment?saturate(fixedState[0]):fixedState[0];
   if(gl_clamp_fragment){primary=saturate(primary);sampled=saturate(sampled);}
   color.rgb=textureMode.y==2?sampled.rgb:textureMode.y==3?primary.rgb:textureMode.y==5?mix(primary.rgb,sampled.rgb,sampled.a):textureMode.y==6?mix(primary.rgb,environment.rgb,sampled.rgb):textureMode.y==7?primary.rgb+sampled.rgb:primary.rgb*sampled.rgb;
   color.a=textureMode.z==2?sampled.a:textureMode.z==3?primary.a:primary.a*sampled.a;
   if(gl_clamp_fragment)color=saturate(color);
  }}
 if(gl_multitexture)color=gl_sample_texture_units(in,color,point,fixedState[1],textures,volumes,samplers,stages);
 color.rgb+=secondary.rgb;
 if(gl_clamp_fragment)color=saturate(color);
 color.a*=coverage;
 // 與色彩／深度寫入共用 fragment；clear 不啟用 alpha test。
 uint function=uint(fixedState[1].x);float reference=gl_clamp_fragment?saturate(fixedState[1].y):fixedState[1].y;
 if(function){
  float alpha=alpha_to_one?1.0f:color.a;
  if(alpha_scale!=0.0f){
   const float scale=abs(alpha_scale);
   alpha=round(clamp(alpha,alpha_scale<0.0f?-1.0f:0.0f,1.0f)*scale);
   reference=round(reference*scale);
  }
  const bool pass=function==0x207 || (function==0x201 && alpha<reference) || (function==0x202 && alpha==reference) || (function==0x203 && alpha<=reference) || (function==0x204 && alpha>reference) || (function==0x205 && alpha!=reference) || (function==0x206 && alpha>=reference);
  if(!pass)discard_fragment();
 }
 // GL 的顯式霧化座標保留符號，深度來源沿用 |eye.z|。
 float mode=abs(fog[1].w);
 if(mode!=0){float z=fog[1].w<0?in.eyeZ:abs(in.eyeZ),d=fog[1].x*z;
  float f=mode==float(0x2601)?(fog[1].z-z)/(fog[1].z-fog[1].y):mode==float(0x800)?exp(-d):exp(-d*d);
  const float3 fog_color=gl_clamp_fragment?saturate(fog[0].rgb):fog[0].rgb;
  color.rgb=mix(fog_color,color.rgb,clamp(f,0.0f,1.0f));}
 return gl_clamp_output?saturate(color):color;
}
struct FixedColor {float4 color [[color(0)]];GL_FIXED_MASK_FIELD;};
static FixedColor gl_fixed_color(float4 color,constant uint& sample_mask){
 FixedColor out;out.color=color;if(gl_fixed_sample_mask)out.mask=sample_mask;return out;
}
fragment FixedColor fragment_main(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 return gl_fixed_color(fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages),sample_mask);
}

static float point_fragment_state(thread O& in,float2 coordinate,float4 state){
 const uint mode=uint(state.z),r_mode=uint(state.w);
 if(mode&1u){
  const float r=r_mode==0x2000u?in.texcoord.x:r_mode==0x2002u?in.texcoord.z:0.0f;
  in.texcoord=float4(coordinate.x,(mode&2u)?1.0f-coordinate.y:coordinate.y,r,1.0f);
 }
 if(!(mode&4u))return 1.0f;
 const float width=min(in.stipple+1.0f,64.0f);
 const float coverage=clamp(in.stipple*0.5f+0.5f-length((coordinate-0.5f)*width),0.0f,1.0f);
 if(coverage==0.0f)discard_fragment();
 return coverage;
}
fragment FixedColor fragment_point(O in [[stage_in]],float2 coordinate [[point_coord]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 const float coverage=point_fragment_state(in,coordinate,fixedState[1]);
 return gl_fixed_color(fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages,coordinate,coverage),sample_mask);
}
// glDrawPixels／glCopyPixels：pixels[0] 為光柵位置 x、y 與 zoom x、y，pixels[1] 為影像寬、高與繪製表面高度。
// 片段中心換成 GL 視窗座標（左下原點）後依 zoom 換算影像的行與列，超出影像的片段丟棄。
static uint2 pixel_image_texel(float4 position,constant float4* pixels){
 float x=position.x,y=pixels[1].z-position.y;float i=floor((x-pixels[0].x)/pixels[0].z),j=floor((y-pixels[0].y)/pixels[0].w);
 if(i<0 || j<0 || i>=pixels[1].x || j>=pixels[1].y)discard_fragment();
 return uint2(uint(i),uint(j));
}
// 色彩影像取代片段色彩，之後照常經過紋理環境、霧化與 alpha 測試。
fragment FixedColor fragment_pixels(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 O shaded=in;shaded.color=image.read(pixel_image_texel(in.position,pixels));return gl_fixed_color(fixed_fragment(shaded,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages),sample_mask);
}
// 深度影像輸出片段深度（視窗座標 [0,1]），色彩為光柵色彩。
struct PixelDepth {float4 color [[color(0)]];float depth [[depth(any)]];GL_FIXED_MASK_FIELD;};
fragment PixelDepth fragment_pixels_depth(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 PixelDepth out;out.depth=image.read(pixel_image_texel(in.position,pixels)).r;out.color=fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages);if(gl_fixed_sample_mask)out.mask=sample_mask;return out;
}
// glLogicOp：來源與目前像素（framebuffer fetch）換成 8 位元整數，依 4 位元真值表（位元 0＝s&d、1＝s&~d、2＝~s&d、3＝~s&~d）組合。
static float4 logic_operation(float4 source,float4 destination,uint code){
 uint4 s=uint4(round(saturate(source)*255.0f)),d=uint4(round(saturate(destination)*255.0f)),r=uint4(0);
 if(code&1u)r|=s&d;if(code&2u)r|=s&~d;if(code&4u)r|=~s&d;if(code&8u)r|=~s&~d;
 return float4(r&255u)/255.0f;
}

// 可程式化頂點的傳統輸出，接入與固定管線共用的紋理、次色、霧化與 Alpha Test。
static O gl_legacy_fragment_input(LegacyFragmentIn in,bool facing,uint flags){
 O out{};
 const bool back=(flags&1u) && !facing;
 out.position=in.position;out.eyeZ=in.fog;out.texcoord=in.tc0;
 out.color=back?in.back:in.front;
 out.secondary=(flags&2u)?(back?in.backSecondary:in.frontSecondary):float4(0);
 if(gl_flat_shading){
  out.flat_color=back?in.backFlat:in.frontFlat;
  out.flat_secondary=(flags&2u)?(back?in.backSecondaryFlat:in.frontSecondaryFlat):float4(0);
 }
 if(gl_multitexture){
  out.tc1=in.tc1;out.tc2=in.tc2;out.tc3=in.tc3;out.tc4=in.tc4;
  out.tc5=in.tc5;out.tc6=in.tc6;out.tc7=in.tc7;
 }
 return out;
}
#define GL_LEGACY_COLOR_SLOTS(M) M(0,6,14) M(1,7,15) M(2,8,16) M(3,9,17) M(4,10,18) M(5,11,19) M(6,12,20) M(7,13,21)
#define GL_LEGACY_TARGET_FLAGS(i,write_id,fetch_id) \
 constant bool gl_legacy_write##i [[function_constant(write_id)]]; \
 constant bool gl_legacy_fetch##i [[function_constant(fetch_id)]];
GL_LEGACY_COLOR_SLOTS(GL_LEGACY_TARGET_FLAGS)
#undef GL_LEGACY_TARGET_FLAGS
#define GL_LEGACY_COLOR_FIELD(i,write_id,fetch_id) float4 color##i [[color(i),function_constant(gl_legacy_write##i)]];
struct LegacyColor {GL_LEGACY_COLOR_SLOTS(GL_LEGACY_COLOR_FIELD) GL_FIXED_MASK_FIELD;};
#undef GL_LEGACY_COLOR_FIELD
static LegacyColor gl_legacy_color(float4 color,uint clamp_mask,constant uint& sample_mask){
 LegacyColor out;
 #define GL_LEGACY_WRITE_COLOR(i,write_id,fetch_id) \
  if(gl_legacy_write##i)out.color##i=(clamp_mask&(1u<<i))?saturate(color):color;
 GL_LEGACY_COLOR_SLOTS(GL_LEGACY_WRITE_COLOR)
 #undef GL_LEGACY_WRITE_COLOR
 if(gl_fixed_sample_mask)out.mask=sample_mask;
 return out;
}
#define GL_LEGACY_FRAGMENT_ARGS LegacyFragmentIn in [[stage_in]],bool facing [[front_facing]], \
 texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]], \
 constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]], \
 constant uint* stipple [[buffer(3)]],constant uint4& state [[buffer(8)]]
#define GL_LEGACY_FRAGMENT_COLOR fixed_fragment(shaded,tex,volume,sample,textureMode,fog,fixedState,stipple, \
 textures,volumes,samplers,stages,coordinate,coverage,as_type<float>(state.y),(state.x&4u)!=0)
#define GL_LEGACY_FETCH_COLOR(i,write_id,fetch_id) float4 destination##i [[color(i),function_constant(gl_legacy_fetch##i)]],
#define GL_LEGACY_APPLY_LOGIC(i,write_id,fetch_id) \
 if(gl_legacy_fetch##i)out.color##i=logic_operation(out.color##i,destination##i,logic);
fragment LegacyColor legacy_fragment_main(GL_LEGACY_FRAGMENT_ARGS,GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 const O shaded=gl_legacy_fragment_input(in,facing,state.x);
 const float2 coordinate=0;const float coverage=1.0f;
 return gl_legacy_color(GL_LEGACY_FRAGMENT_COLOR,state.z,sample_mask);
}
fragment LegacyColor legacy_fragment_point(GL_LEGACY_FRAGMENT_ARGS,float2 coordinate [[point_coord]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 O shaded=gl_legacy_fragment_input(in,facing,state.x);
 const float coverage=point_fragment_state(shaded,coordinate,fixedState[1]);
 return gl_legacy_color(GL_LEGACY_FRAGMENT_COLOR,state.z,sample_mask);
}
fragment LegacyColor legacy_fragment_logic(GL_LEGACY_FRAGMENT_ARGS,GL_LEGACY_COLOR_SLOTS(GL_LEGACY_FETCH_COLOR)
 constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 const O shaded=gl_legacy_fragment_input(in,facing,state.x);
 const float2 coordinate=0;const float coverage=1.0f;
 LegacyColor out=gl_legacy_color(GL_LEGACY_FRAGMENT_COLOR,state.z,sample_mask);
 GL_LEGACY_COLOR_SLOTS(GL_LEGACY_APPLY_LOGIC)
 return out;
}
fragment LegacyColor legacy_fragment_point_logic(GL_LEGACY_FRAGMENT_ARGS,float2 coordinate [[point_coord]],GL_LEGACY_COLOR_SLOTS(GL_LEGACY_FETCH_COLOR)
 constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 O shaded=gl_legacy_fragment_input(in,facing,state.x);
 const float coverage=point_fragment_state(shaded,coordinate,fixedState[1]);
 LegacyColor out=gl_legacy_color(GL_LEGACY_FRAGMENT_COLOR,state.z,sample_mask);
 GL_LEGACY_COLOR_SLOTS(GL_LEGACY_APPLY_LOGIC)
 return out;
}
#undef GL_LEGACY_APPLY_LOGIC
#undef GL_LEGACY_FETCH_COLOR
#undef GL_LEGACY_FRAGMENT_COLOR
#undef GL_LEGACY_FRAGMENT_ARGS
#undef GL_LEGACY_COLOR_SLOTS

fragment FixedColor fragment_main_logic(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],float4 destination [[color(0)]],constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 return gl_fixed_color(logic_operation(fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages),destination,logic),sample_mask);
}
fragment FixedColor fragment_point_logic(O in [[stage_in]],float2 coordinate [[point_coord]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],float4 destination [[color(0)]],constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 const float coverage=point_fragment_state(in,coordinate,fixedState[1]);
 return gl_fixed_color(logic_operation(fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages,coordinate,coverage),destination,logic),sample_mask);
}
fragment FixedColor fragment_pixels_logic(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],float4 destination [[color(0)]],constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 O shaded=in;shaded.color=image.read(pixel_image_texel(in.position,pixels));return gl_fixed_color(logic_operation(fixed_fragment(shaded,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages),destination,logic),sample_mask);
}
fragment PixelDepth fragment_pixels_depth_logic(O in [[stage_in]],texture2d<float> tex [[texture(0)]],texture3d<float> volume [[texture(2)]],sampler sample [[sampler(0)]],constant uint4& textureMode [[buffer(0)]],constant float4* fog [[buffer(1)]],constant float4* fixedState [[buffer(2)]],constant uint* stipple [[buffer(3)]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],float4 destination [[color(0)]],constant uint& logic [[buffer(5)]],GL_EXTRA_TEXTURE_ARGS,GL_FIXED_MASK_ARG){
 PixelDepth out;out.depth=image.read(pixel_image_texel(in.position,pixels)).r;out.color=logic_operation(fixed_fragment(in,tex,volume,sample,textureMode,fog,fixedState,stipple,textures,volumes,samplers,stages),destination,logic);if(gl_fixed_sample_mask)out.mask=sample_mask;return out;
}
// glAccum(GL_RETURN)：累積緩衝與繪製表面同為 Metal 座標，乘上 value 並依片段箝位狀態寫回。
fragment FixedColor fragment_accum_return(O in [[stage_in]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],GL_FIXED_MASK_ARG){
 float4 color=image.read(uint2(in.position.xy))*pixels[0].x;
 return gl_fixed_color(gl_clamp_output?saturate(color):color,sample_mask);
}
// glAccum 其餘運算與 glClear(GL_ACCUM_BUFFER_BIT)：params[0] 為 value 與運算（0 為清除），params[1] 為清除值；region 為剪裁矩形。
kernel void accum_operation(texture2d<float,access::read_write> accum [[texture(0)]],texture2d<float,access::read> color [[texture(1)]],constant float4* params [[buffer(0)]],constant uint4& region [[buffer(1)]],uint2 id [[thread_position_in_grid]]){
 if(id.x>=region.z || id.y>=region.w)return;uint2 at=region.xy+id;uint op=uint(params[0].y);float value=params[0].x;float4 result;
 if(op==0x100u)result=accum.read(at)+value*color.read(at);else if(op==0x101u)result=value*color.read(at);else if(op==0x103u)result=accum.read(at)*value;else if(op==0x104u)result=accum.read(at)+value;else result=params[1];
 accum.write(result,at);
}
// 模板影像直接輸出模板值，色彩寫入遮罩關閉。
struct PixelStencil {float4 color [[color(0)]];uint stencil [[stencil]];GL_FIXED_MASK_FIELD;};
fragment PixelStencil fragment_pixels_stencil(O in [[stage_in]],texture2d<float> image [[texture(1)]],constant float4* pixels [[buffer(4)]],GL_FIXED_MASK_ARG){
 PixelStencil out;out.color=float4(0);out.stencil=uint(image.read(pixel_image_texel(in.position,pixels)).r);if(gl_fixed_sample_mask)out.mask=sample_mask;return out;
}

// D3D9 原始 XYZ 頂點由 GPU 依 world、view、projection 順序轉換。
struct FixedV {float4 position,color,texcoord,secondary;};
vertex O fixed_vertex_main(const device FixedV* vertices [[buffer(0)]],constant float4x4* matrices [[buffer(1)]],constant float2& viewport [[buffer(2)]],uint id [[vertex_id]]){
 // 視空間 z 供霧化使用（D3D9 的頂點霧以 world×view 後的 z 為距離）。
 float4 eye=matrices[1]*(matrices[0]*vertices[id].position);float4 position=matrices[2]*eye;
 position.x+=position.w/viewport.x;position.y-=position.w/viewport.y;
 // 沿用既有 D3D9 → GL → Metal 的半像素與深度轉換。
 position.z=2*position.z-position.w;position.z=(position.z+position.w)*0.5;
 O out;out.secondary=vertices[id].secondary;out.position=position;out.color=clamp(vertices[id].color,0.0f,1.0f);out.texcoord=vertices[id].texcoord;out.eyeZ=eye.z;out.point=1;out.stipple=0;
 if(gl_flat_shading){out.flat_color=out.color;out.flat_secondary=out.secondary;}
 return out;
}

// glBlitFramebuffer：全螢幕三角形，片段依目的像素中心反推來源位置（含鏡像、縮放與上下翻轉）。
// p[0]＝目的矩形起點與每個目的像素對應的來源步長；p[1]＝來源矩形起點，z／w 為來源／目的是視窗時的翻轉高度（0 表示 framebuffer 物件，列序與 GL 相同）；
// p[2]＝來源 mip 層的寬高與層級。遮罩、混色與深度模板測試都不套用（剪裁由 encoder 的剪裁矩形處理）。
struct BlitPosition {float4 position [[position]];};
vertex BlitPosition blit_vertex(uint id [[vertex_id]]){
 const float2 uv=float2((id<<1)&2,id&2);BlitPosition out;out.position=float4(uv*2-1,0,1);return out;
}
static float2 blit_source(float4 position,constant float4* p){
 const float2 g=float2(position.x,p[1].w>0?p[1].w-position.y:position.y);
 float2 s=p[1].xy+(g-p[0].xy)*p[0].zw;if(p[1].z>0)s.y=p[1].z-s.y;return s;
}
static uint2 blit_texel(float4 position,constant float4* p){return uint2(clamp(floor(blit_source(position,p)),float2(0),p[2].xy-1));}
fragment float4 blit_color(BlitPosition in [[stage_in]],texture2d<float> source [[texture(0)]],sampler smp [[sampler(0)]],constant float4* p [[buffer(0)]]){
 return source.sample(smp,blit_source(in.position,p)/p[2].xy,level(p[2].w));
}
struct BlitDepth {float depth [[depth(any)]];};
fragment float4 gl_clear_float(constant float4& value [[buffer(0)]]){return value;}
fragment int4 gl_clear_sint(constant int4& value [[buffer(0)]]){return value;}
fragment uint4 gl_clear_uint(constant uint4& value [[buffer(0)]]){return value;}
fragment BlitDepth gl_clear_depth(constant float& value [[buffer(0)]]){return {value};}
fragment BlitDepth blit_depth(BlitPosition in [[stage_in]],depth2d<float> depth [[texture(0)]],constant float4* p [[buffer(0)]]){
 BlitDepth out;out.depth=depth.read(blit_texel(in.position,p),uint(p[2].w));return out;
}
struct BlitStencil {uint stencil [[stencil]];};
fragment BlitStencil blit_stencil(BlitPosition in [[stage_in]],texture2d<uint> stencil [[texture(1)]],constant float4* p [[buffer(0)]]){
 BlitStencil out;out.stencil=stencil.read(blit_texel(in.position,p),uint(p[2].w)).r;return out;
}
struct BlitDepthStencil {float depth [[depth(any)]];uint stencil [[stencil]];};
// 每個來源像素產生一個矩形，交由 Metal 處理縮放、反向像素倍率和各樣本的覆蓋範圍。
struct DepthStencilPixel {float4 position [[position]];uint2 texel [[flat]];};
vertex DepthStencilPixel draw_pixels_depth_stencil_vertex(uint corner [[vertex_id]],uint instance [[instance_id]],
                                                          constant float4* params [[buffer(0)]]){
 const uint width=uint(params[1].x);
 const uint2 texel=uint2(instance%width,instance/width);
 const float2 window=params[0].xy+float2(texel+uint2(corner&1,corner>>1))*params[0].zw;
 return {float4(window*params[1].yz+float2(-1,params[1].w),0,1),texel};
}
fragment BlitDepthStencil draw_pixels_depth_stencil(DepthStencilPixel in [[stage_in]],texture2d<float> source [[texture(0)]]){
 const float2 value=source.read(in.texel).rg;
 return {value.x,uint(value.y)};
}
fragment BlitDepth draw_pixels_depth_plane(DepthStencilPixel in [[stage_in]],texture2d<float> source [[texture(0)]]){
 return {source.read(in.texel).r};
}
fragment BlitStencil draw_pixels_stencil_plane(DepthStencilPixel in [[stage_in]],texture2d<float> source [[texture(0)]]){
 return {uint(source.read(in.texel).g)};
}
fragment BlitDepthStencil blit_depth_stencil(BlitPosition in [[stage_in]],depth2d<float> depth [[texture(0)]],texture2d<uint> stencil [[texture(1)]],constant float4* p [[buffer(0)]]){
 const uint2 t=blit_texel(in.position,p);const uint lod=uint(p[2].w);BlitDepthStencil out;out.depth=depth.read(t,lod);out.stencil=stencil.read(t,lod).r;return out;
}
fragment float4 blit_color_ms(BlitPosition in [[stage_in]],texture2d_ms<float,access::read> source [[texture(0)]],
                             constant float4* p [[buffer(0)]],uint sample [[sample_id]]){
 return source.read(blit_texel(in.position,p),sample);
}
fragment BlitDepth blit_depth_ms(BlitPosition in [[stage_in]],depth2d_ms<float,access::read> source [[texture(0)]],
                                 constant float4* p [[buffer(0)]],uint sample [[sample_id]]){
 return {source.read(blit_texel(in.position,p),sample)};
}
fragment BlitStencil blit_stencil_ms(BlitPosition in [[stage_in]],texture2d_ms<uint,access::read> source [[texture(1)]],
                                     constant float4* p [[buffer(0)]],uint sample [[sample_id]]){
 return {source.read(blit_texel(in.position,p),sample).r};
}
fragment BlitDepthStencil blit_depth_stencil_ms(BlitPosition in [[stage_in]],depth2d_ms<float,access::read> depth [[texture(0)]],
                                               texture2d_ms<uint,access::read> stencil [[texture(1)]],
                                               constant float4* p [[buffer(0)]],uint sample [[sample_id]]){
 const auto texel=blit_texel(in.position,p);
 return {depth.read(texel,sample),stencil.read(texel,sample).r};
}
