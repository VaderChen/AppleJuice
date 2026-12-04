// 未提供的繪製方法在 Flush／EndDraw 回報錯誤。各入口依介面的完整參數版面返回。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#define UNAVAILABLE_OBJECT(name,args,out) static HRESULT WINAPI name args { if(!out)return E_POINTER; *out=NULL; return E_NOTIMPL; }
#define UNAVAILABLE_RESULT(name,args) static HRESULT WINAPI name args { return E_NOTIMPL; }
#define UNAVAILABLE_DRAW(name,args) static void WINAPI name args { mark((Context *)This,E_NOTIMPL); }

UNAVAILABLE_OBJECT(unavailable_factory_CreateRectangleGeometry,(ID2D1Factory *This, const D2D1_RECT_F *rectangle, ID2D1RectangleGeometry **rectangleGeometry),rectangleGeometry)
UNAVAILABLE_OBJECT(unavailable_factory_CreateRoundedRectangleGeometry,(ID2D1Factory *This, const D2D1_ROUNDED_RECT *roundedRectangle, ID2D1RoundedRectangleGeometry **roundedRectangleGeometry),roundedRectangleGeometry)
UNAVAILABLE_OBJECT(unavailable_factory_CreateEllipseGeometry,(ID2D1Factory *This, const D2D1_ELLIPSE *ellipse, ID2D1EllipseGeometry **ellipseGeometry),ellipseGeometry)
UNAVAILABLE_OBJECT(unavailable_factory_CreateGeometryGroup,(ID2D1Factory *This, D2D1_FILL_MODE fillMode, ID2D1Geometry **geometries, UINT geometriesCount, ID2D1GeometryGroup **geometryGroup),geometryGroup)
UNAVAILABLE_OBJECT(unavailable_factory_CreateTransformedGeometry,(ID2D1Factory *This, ID2D1Geometry *sourceGeometry, const D2D1_MATRIX_3X2_F *transform, ID2D1TransformedGeometry **transformedGeometry),transformedGeometry)
UNAVAILABLE_OBJECT(unavailable_factory_CreatePathGeometry,(ID2D1Factory *This, ID2D1PathGeometry **pathGeometry),pathGeometry)
UNAVAILABLE_OBJECT(unavailable_factory_CreateStrokeStyle,(ID2D1Factory *This, const D2D1_STROKE_STYLE_PROPERTIES *strokeStyleProperties, const FLOAT *dashes, UINT dashesCount, ID2D1StrokeStyle **strokeStyle),strokeStyle)
UNAVAILABLE_OBJECT(unavailable_factory_CreateDrawingStateBlock,(ID2D1Factory *This, const D2D1_DRAWING_STATE_DESCRIPTION *drawingStateDescription, IDWriteRenderingParams *textRenderingParams, ID2D1DrawingStateBlock **drawingStateBlock),drawingStateBlock)
UNAVAILABLE_OBJECT(unavailable_factory_CreateWicBitmapRenderTarget,(ID2D1Factory *This, IWICBitmap *target, const D2D1_RENDER_TARGET_PROPERTIES *renderTargetProperties, ID2D1RenderTarget **renderTarget),renderTarget)
UNAVAILABLE_OBJECT(unavailable_factory_CreateHwndRenderTarget,(ID2D1Factory *This, const D2D1_RENDER_TARGET_PROPERTIES *renderTargetProperties, const D2D1_HWND_RENDER_TARGET_PROPERTIES *hwndRenderTargetProperties, ID2D1HwndRenderTarget **hwndRenderTarget),hwndRenderTarget)
UNAVAILABLE_OBJECT(unavailable_factory_CreateDCRenderTarget,(ID2D1Factory *This, const D2D1_RENDER_TARGET_PROPERTIES *renderTargetProperties, ID2D1DCRenderTarget **dcRenderTarget),dcRenderTarget)
UNAVAILABLE_OBJECT(unavailable_factory1_CreateStrokeStyle,(ID2D1Factory1 *This, CONST D2D1_STROKE_STYLE_PROPERTIES1 *strokeStyleProperties, CONST FLOAT *dashes, UINT32 dashesCount, ID2D1StrokeStyle1 **strokeStyle),strokeStyle)
UNAVAILABLE_OBJECT(unavailable_factory1_CreatePathGeometry,(ID2D1Factory1 *This, ID2D1PathGeometry1 **pathGeometry),pathGeometry)
UNAVAILABLE_OBJECT(unavailable_factory1_CreateDrawingStateBlock,(ID2D1Factory1 *This, CONST D2D1_DRAWING_STATE_DESCRIPTION1 *drawingStateDescription, IDWriteRenderingParams *textRenderingParams, ID2D1DrawingStateBlock1 **drawingStateBlock),drawingStateBlock)
UNAVAILABLE_OBJECT(unavailable_factory1_CreateGdiMetafile,(ID2D1Factory1 *This, IStream *metafileStream, ID2D1GdiMetafile **metafile),metafile)
UNAVAILABLE_RESULT(unavailable_factory1_RegisterEffectFromStream,(ID2D1Factory1 *This, REFCLSID classId, IStream *propertyXml, CONST D2D1_PROPERTY_BINDING *bindings, UINT32 bindingsCount, CONST PD2D1_EFFECT_FACTORY effectFactory))
UNAVAILABLE_RESULT(unavailable_factory1_RegisterEffectFromString,(ID2D1Factory1 *This, REFCLSID classId, PCWSTR propertyXml, CONST D2D1_PROPERTY_BINDING *bindings, UINT32 bindingsCount, CONST PD2D1_EFFECT_FACTORY effectFactory))
UNAVAILABLE_RESULT(unavailable_factory1_UnregisterEffect,(ID2D1Factory1 *This, REFCLSID classId))
UNAVAILABLE_RESULT(unavailable_factory1_GetRegisteredEffects,(ID2D1Factory1 *This, CLSID *effects, UINT32 effectsCount, UINT32 *effectsReturned, UINT32 *effectsRegistered))
UNAVAILABLE_OBJECT(unavailable_factory1_GetEffectProperties,(ID2D1Factory1 *This, REFCLSID effectId, ID2D1Properties **properties),properties)
UNAVAILABLE_OBJECT(unavailable_device_CreatePrintControl,(ID2D1Device *This, IWICImagingFactory *wicFactory, IPrintDocumentPackageTarget *documentTarget, CONST D2D1_PRINT_CONTROL_PROPERTIES *printControlProperties, ID2D1PrintControl **printControl),printControl)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateBitmapBrush,(ID2D1RenderTarget *This, ID2D1Bitmap *bitmap, const D2D1_BITMAP_BRUSH_PROPERTIES *bitmapBrushProperties, const D2D1_BRUSH_PROPERTIES *brushProperties, ID2D1BitmapBrush **bitmapBrush),bitmapBrush)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateGradientStopCollection,(ID2D1RenderTarget *This, const D2D1_GRADIENT_STOP *gradientStops, UINT gradientStopsCount, D2D1_GAMMA colorInterpolationGamma, D2D1_EXTEND_MODE extendMode, ID2D1GradientStopCollection **gradientStopCollection),gradientStopCollection)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateLinearGradientBrush,(ID2D1RenderTarget *This, const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES *linearGradientBrushProperties, const D2D1_BRUSH_PROPERTIES *brushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1LinearGradientBrush **linearGradientBrush),linearGradientBrush)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateRadialGradientBrush,(ID2D1RenderTarget *This, const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES *radialGradientBrushProperties, const D2D1_BRUSH_PROPERTIES *brushProperties, ID2D1GradientStopCollection *gradientStopCollection, ID2D1RadialGradientBrush **radialGradientBrush),radialGradientBrush)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateCompatibleRenderTarget,(ID2D1RenderTarget *This, const D2D1_SIZE_F *desiredSize, const D2D1_SIZE_U *desiredPixelSize, const D2D1_PIXEL_FORMAT *desiredFormat, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS options, ID2D1BitmapRenderTarget **bitmapRenderTarget),bitmapRenderTarget)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateLayer,(ID2D1RenderTarget *This, const D2D1_SIZE_F *size, ID2D1Layer **layer),layer)
UNAVAILABLE_OBJECT(unavailable_rendertarget_CreateMesh,(ID2D1RenderTarget *This, ID2D1Mesh **mesh),mesh)
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawLine,(ID2D1RenderTarget *This, D2D1_POINT_2F point0, D2D1_POINT_2F point1, ID2D1Brush *brush, FLOAT strokeWidth, ID2D1StrokeStyle *strokeStyle))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawRectangle,(ID2D1RenderTarget *This, const D2D1_RECT_F *rect, ID2D1Brush *brush, FLOAT strokeWidth, ID2D1StrokeStyle *strokeStyle))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawRoundedRectangle,(ID2D1RenderTarget *This, const D2D1_ROUNDED_RECT *roundedRect, ID2D1Brush *brush, FLOAT strokeWidth, ID2D1StrokeStyle *strokeStyle))
UNAVAILABLE_DRAW(unavailable_rendertarget_FillRoundedRectangle,(ID2D1RenderTarget *This, const D2D1_ROUNDED_RECT *roundedRect, ID2D1Brush *brush))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawEllipse,(ID2D1RenderTarget *This, const D2D1_ELLIPSE *ellipse, ID2D1Brush *brush, FLOAT strokeWidth, ID2D1StrokeStyle *strokeStyle))
UNAVAILABLE_DRAW(unavailable_rendertarget_FillEllipse,(ID2D1RenderTarget *This, const D2D1_ELLIPSE *ellipse, ID2D1Brush *brush))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawGeometry,(ID2D1RenderTarget *This, ID2D1Geometry *geometry, ID2D1Brush *brush, FLOAT strokeWidth, ID2D1StrokeStyle *strokeStyle))
UNAVAILABLE_DRAW(unavailable_rendertarget_FillGeometry,(ID2D1RenderTarget *This, ID2D1Geometry *geometry, ID2D1Brush *brush, ID2D1Brush *opacityBrush))
UNAVAILABLE_DRAW(unavailable_rendertarget_FillMesh,(ID2D1RenderTarget *This, ID2D1Mesh *mesh, ID2D1Brush *brush))
UNAVAILABLE_DRAW(unavailable_rendertarget_FillOpacityMask,(ID2D1RenderTarget *This, ID2D1Bitmap *opacityMask, ID2D1Brush *brush, D2D1_OPACITY_MASK_CONTENT content, const D2D1_RECT_F *destinationRectangle, const D2D1_RECT_F *sourceRectangle))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawBitmap,(ID2D1RenderTarget *This, ID2D1Bitmap *bitmap, const D2D1_RECT_F *destinationRectangle, FLOAT opacity, D2D1_BITMAP_INTERPOLATION_MODE interpolationMode, const D2D1_RECT_F *sourceRectangle))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawText,(ID2D1RenderTarget *This, const WCHAR *string, UINT stringLength, IDWriteTextFormat *textFormat, const D2D1_RECT_F *layoutRect, ID2D1Brush *defaultForegroundBrush, D2D1_DRAW_TEXT_OPTIONS options, DWRITE_MEASURING_MODE measuringMode))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawTextLayout,(ID2D1RenderTarget *This, D2D1_POINT_2F origin, IDWriteTextLayout *textLayout, ID2D1Brush *defaultForegroundBrush, D2D1_DRAW_TEXT_OPTIONS options))
UNAVAILABLE_DRAW(unavailable_rendertarget_DrawGlyphRun,(ID2D1RenderTarget *This, D2D1_POINT_2F baselineOrigin, const DWRITE_GLYPH_RUN *glyphRun, ID2D1Brush *foregroundBrush, DWRITE_MEASURING_MODE measuringMode))
UNAVAILABLE_DRAW(unavailable_rendertarget_PushLayer,(ID2D1RenderTarget *This, const D2D1_LAYER_PARAMETERS *layerParameters, ID2D1Layer *layer))
UNAVAILABLE_DRAW(unavailable_rendertarget_PopLayer,(ID2D1RenderTarget *This))
UNAVAILABLE_DRAW(unavailable_rendertarget_SaveDrawingState,(ID2D1RenderTarget *This, ID2D1DrawingStateBlock *drawingStateBlock))
UNAVAILABLE_DRAW(unavailable_rendertarget_RestoreDrawingState,(ID2D1RenderTarget *This, ID2D1DrawingStateBlock *drawingStateBlock))
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateColorContext,(ID2D1DeviceContext *This, D2D1_COLOR_SPACE space, CONST BYTE *profile, UINT32 profileSize, ID2D1ColorContext **colorContext),colorContext)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateColorContextFromFilename,(ID2D1DeviceContext *This, PCWSTR filename, ID2D1ColorContext **colorContext),colorContext)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateColorContextFromWicColorContext,(ID2D1DeviceContext *This, IWICColorContext *wicColorContext, ID2D1ColorContext **colorContext),colorContext)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateEffect,(ID2D1DeviceContext *This, REFCLSID effectId, ID2D1Effect **effect),effect)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateGradientStopCollection,(ID2D1DeviceContext *This, CONST D2D1_GRADIENT_STOP *straightAlphaGradientStops, UINT32 straightAlphaGradientStopsCount, D2D1_COLOR_SPACE preInterpolationSpace, D2D1_COLOR_SPACE postInterpolationSpace, D2D1_BUFFER_PRECISION bufferPrecision, D2D1_EXTEND_MODE extendMode, D2D1_COLOR_INTERPOLATION_MODE colorInterpolationMode, ID2D1GradientStopCollection1 **gradientStopCollection1),gradientStopCollection1)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateImageBrush,(ID2D1DeviceContext *This, struct ID2D1Image *image, CONST D2D1_IMAGE_BRUSH_PROPERTIES *imageBrushProperties, CONST D2D1_BRUSH_PROPERTIES *brushProperties, ID2D1ImageBrush **imageBrush),imageBrush)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateBitmapBrush,(ID2D1DeviceContext *This, ID2D1Bitmap *bitmap, CONST D2D1_BITMAP_BRUSH_PROPERTIES1 *bitmapBrushProperties, CONST D2D1_BRUSH_PROPERTIES *brushProperties, ID2D1BitmapBrush1 **bitmapBrush),bitmapBrush)
UNAVAILABLE_OBJECT(unavailable_devicecontext_CreateCommandList,(ID2D1DeviceContext *This, ID2D1CommandList **commandList),commandList)
UNAVAILABLE_RESULT(unavailable_devicecontext_GetGlyphRunWorldBounds,(ID2D1DeviceContext *This, D2D1_POINT_2F baselineOrigin, CONST DWRITE_GLYPH_RUN *glyphRun, DWRITE_MEASURING_MODE measuringMode, D2D1_RECT_F *bounds))
UNAVAILABLE_DRAW(unavailable_devicecontext_DrawGlyphRun,(ID2D1DeviceContext *This, D2D1_POINT_2F baselineOrigin, CONST DWRITE_GLYPH_RUN *glyphRun, CONST DWRITE_GLYPH_RUN_DESCRIPTION *glyphRunDescription, ID2D1Brush *foregroundBrush, DWRITE_MEASURING_MODE measuringMode))
UNAVAILABLE_DRAW(unavailable_devicecontext_DrawImage,(ID2D1DeviceContext *This, struct ID2D1Image *image, CONST D2D1_POINT_2F *targetOffset, CONST D2D1_RECT_F *imageRectangle, D2D1_INTERPOLATION_MODE interpolationMode, D2D1_COMPOSITE_MODE compositeMode))
UNAVAILABLE_DRAW(unavailable_devicecontext_DrawGdiMetafile,(ID2D1DeviceContext *This, ID2D1GdiMetafile *gdiMetafile, CONST D2D1_POINT_2F *targetOffset))
UNAVAILABLE_DRAW(unavailable_devicecontext_DrawBitmap,(ID2D1DeviceContext *This, ID2D1Bitmap *bitmap, CONST D2D1_RECT_F *destinationRectangle, FLOAT opacity, D2D1_INTERPOLATION_MODE interpolationMode, CONST D2D1_RECT_F *sourceRectangle, CONST D2D1_MATRIX_4X4_F *perspectiveTransform))
UNAVAILABLE_DRAW(unavailable_devicecontext_PushLayer,(ID2D1DeviceContext *This, CONST D2D1_LAYER_PARAMETERS1 *layerParameters, ID2D1Layer *layer))
UNAVAILABLE_RESULT(unavailable_devicecontext_InvalidateEffectInputRectangle,(ID2D1DeviceContext *This, ID2D1Effect *effect, UINT32 input, CONST D2D1_RECT_F *inputRectangle))
UNAVAILABLE_RESULT(unavailable_devicecontext_GetEffectInvalidRectangleCount,(ID2D1DeviceContext *This, ID2D1Effect *effect, UINT32 *rectangleCount))
UNAVAILABLE_RESULT(unavailable_devicecontext_GetEffectInvalidRectangles,(ID2D1DeviceContext *This, ID2D1Effect *effect, D2D1_RECT_F *rectangles, UINT32 rectanglesCount))
UNAVAILABLE_RESULT(unavailable_devicecontext_GetEffectRequiredInputRectangles,(ID2D1DeviceContext *This, ID2D1Effect *renderEffect, CONST D2D1_RECT_F *renderImageRectangle, CONST D2D1_EFFECT_INPUT_DESCRIPTION *inputDescriptions, D2D1_RECT_F *requiredInputRects, UINT32 inputCount))
UNAVAILABLE_DRAW(unavailable_devicecontext_FillOpacityMask,(ID2D1DeviceContext *This, ID2D1Bitmap *opacityMask, ID2D1Brush *brush, CONST D2D1_RECT_F *destinationRectangle, CONST D2D1_RECT_F *sourceRectangle))

#undef UNAVAILABLE_OBJECT
#undef UNAVAILABLE_RESULT
#undef UNAVAILABLE_DRAW
#pragma GCC diagnostic pop

#define OBJECT_VTABLE {object_query,object_add,object_release}
#define RESOURCE_VTABLE {.Base=OBJECT_VTABLE,.GetFactory=get_factory}
#define AGGREGATE_SLOT(type,iface,method) (type (WINAPI *)(iface *))(void (WINAPI *)(void))method##_abi

static const ID2D1Factory1Vtbl factory_vtable={
    .Base={
        .Base=OBJECT_VTABLE,
        .ReloadSystemMetrics=reload_metrics,
        .GetDesktopDpi=get_desktop_dpi,
        .CreateRectangleGeometry=unavailable_factory_CreateRectangleGeometry,
        .CreateRoundedRectangleGeometry=unavailable_factory_CreateRoundedRectangleGeometry,
        .CreateEllipseGeometry=unavailable_factory_CreateEllipseGeometry,
        .CreateGeometryGroup=unavailable_factory_CreateGeometryGroup,
        .CreateTransformedGeometry=unavailable_factory_CreateTransformedGeometry,
        .CreatePathGeometry=unavailable_factory_CreatePathGeometry,
        .CreateStrokeStyle=unavailable_factory_CreateStrokeStyle,
        .CreateDrawingStateBlock=unavailable_factory_CreateDrawingStateBlock,
        .CreateWicBitmapRenderTarget=unavailable_factory_CreateWicBitmapRenderTarget,
        .CreateHwndRenderTarget=unavailable_factory_CreateHwndRenderTarget,
        .CreateDxgiSurfaceRenderTarget=factory_create_surface_target,
        .CreateDCRenderTarget=unavailable_factory_CreateDCRenderTarget,
    },
    .CreateDevice=factory_create_device,
    .CreateStrokeStyle=unavailable_factory1_CreateStrokeStyle,
    .CreatePathGeometry=unavailable_factory1_CreatePathGeometry,
    .CreateDrawingStateBlock=unavailable_factory1_CreateDrawingStateBlock,
    .CreateGdiMetafile=unavailable_factory1_CreateGdiMetafile,
    .RegisterEffectFromStream=unavailable_factory1_RegisterEffectFromStream,
    .RegisterEffectFromString=unavailable_factory1_RegisterEffectFromString,
    .UnregisterEffect=unavailable_factory1_UnregisterEffect,
    .GetRegisteredEffects=unavailable_factory1_GetRegisteredEffects,
    .GetEffectProperties=unavailable_factory1_GetEffectProperties,
};

static const ID2D1DeviceVtbl device_vtable={
    .Base=RESOURCE_VTABLE,
    .CreateDeviceContext=device_create_context,
    .CreatePrintControl=unavailable_device_CreatePrintControl,
    .SetMaximumTextureMemory=set_memory_limit,
    .GetMaximumTextureMemory=get_memory_limit,
    .ClearResources=clear_resources,
};

static const ID2D1DeviceContextVtbl context_vtable={
    .Base={
        .Base=RESOURCE_VTABLE,
        .CreateBitmap=create_base_bitmap,
        .CreateBitmapFromWicBitmap=base_bitmap_from_wic,
        .CreateSharedBitmap=create_shared_bitmap,
        .CreateBitmapBrush=unavailable_rendertarget_CreateBitmapBrush,
        .CreateSolidColorBrush=solid_brush,
        .CreateGradientStopCollection=unavailable_rendertarget_CreateGradientStopCollection,
        .CreateLinearGradientBrush=unavailable_rendertarget_CreateLinearGradientBrush,
        .CreateRadialGradientBrush=unavailable_rendertarget_CreateRadialGradientBrush,
        .CreateCompatibleRenderTarget=unavailable_rendertarget_CreateCompatibleRenderTarget,
        .CreateLayer=unavailable_rendertarget_CreateLayer,
        .CreateMesh=unavailable_rendertarget_CreateMesh,
        .DrawLine=unavailable_rendertarget_DrawLine,
        .DrawRectangle=unavailable_rendertarget_DrawRectangle,
        .FillRectangle=fill_rect,
        .DrawRoundedRectangle=unavailable_rendertarget_DrawRoundedRectangle,
        .FillRoundedRectangle=unavailable_rendertarget_FillRoundedRectangle,
        .DrawEllipse=unavailable_rendertarget_DrawEllipse,
        .FillEllipse=unavailable_rendertarget_FillEllipse,
        .DrawGeometry=unavailable_rendertarget_DrawGeometry,
        .FillGeometry=unavailable_rendertarget_FillGeometry,
        .FillMesh=unavailable_rendertarget_FillMesh,
        .FillOpacityMask=unavailable_rendertarget_FillOpacityMask,
        .DrawBitmap=unavailable_rendertarget_DrawBitmap,
        .DrawText=unavailable_rendertarget_DrawText,
        .DrawTextLayout=unavailable_rendertarget_DrawTextLayout,
        .DrawGlyphRun=unavailable_rendertarget_DrawGlyphRun,
        .SetTransform=context_transform,
        .GetTransform=read_transform,
        .SetAntialiasMode=set_antialias,
        .GetAntialiasMode=get_antialias,
        .SetTextAntialiasMode=set_text_antialias,
        .GetTextAntialiasMode=get_text_antialias,
        .SetTextRenderingParams=set_text_properties,
        .GetTextRenderingParams=get_text_properties,
        .SetTags=set_tags,
        .GetTags=get_tags,
        .PushLayer=unavailable_rendertarget_PushLayer,
        .PopLayer=unavailable_rendertarget_PopLayer,
        .Flush=flush_draw,
        .SaveDrawingState=unavailable_rendertarget_SaveDrawingState,
        .RestoreDrawingState=unavailable_rendertarget_RestoreDrawingState,
        .PushAxisAlignedClip=push_clip,
        .PopAxisAlignedClip=pop_clip,
        .Clear=clear_color,
        .BeginDraw=begin_draw,
        .EndDraw=end_draw,
        .GetPixelFormat=AGGREGATE_SLOT(D2D1_PIXEL_FORMAT,ID2D1RenderTarget,context_pixel_format),
        .SetDpi=set_dpi,
        .GetDpi=get_dpi,
        .GetSize=AGGREGATE_SLOT(D2D1_SIZE_F,ID2D1RenderTarget,context_size),
        .GetPixelSize=AGGREGATE_SLOT(D2D1_SIZE_U,ID2D1RenderTarget,context_pixels),
        .GetMaximumBitmapSize=max_bitmap_size,
        .IsSupported=context_supports,
    },
    .CreateBitmap=create_bitmap,
    .CreateBitmapFromWicBitmap=bitmap_from_wic,
    .CreateColorContext=unavailable_devicecontext_CreateColorContext,
    .CreateColorContextFromFilename=unavailable_devicecontext_CreateColorContextFromFilename,
    .CreateColorContextFromWicColorContext=unavailable_devicecontext_CreateColorContextFromWicColorContext,
    .CreateBitmapFromDxgiSurface=bitmap_from_surface,
    .CreateEffect=unavailable_devicecontext_CreateEffect,
    .CreateGradientStopCollection=unavailable_devicecontext_CreateGradientStopCollection,
    .CreateImageBrush=unavailable_devicecontext_CreateImageBrush,
    .CreateBitmapBrush=unavailable_devicecontext_CreateBitmapBrush,
    .CreateCommandList=unavailable_devicecontext_CreateCommandList,
    .IsDxgiFormatSupported=context_supports_format,
    .IsBufferPrecisionSupported=supported_precision,
    .GetImageLocalBounds=local_bounds,
    .GetImageWorldBounds=world_bounds,
    .GetGlyphRunWorldBounds=unavailable_devicecontext_GetGlyphRunWorldBounds,
    .GetDevice=get_device,
    .SetTarget=set_target,
    .GetTarget=get_target,
    .SetRenderingControls=set_rendering,
    .GetRenderingControls=get_rendering,
    .SetPrimitiveBlend=set_blend,
    .GetPrimitiveBlend=get_blend,
    .SetUnitMode=set_unit,
    .GetUnitMode=get_unit,
    .DrawGlyphRun=unavailable_devicecontext_DrawGlyphRun,
    .DrawImage=unavailable_devicecontext_DrawImage,
    .DrawGdiMetafile=unavailable_devicecontext_DrawGdiMetafile,
    .DrawBitmap=unavailable_devicecontext_DrawBitmap,
    .PushLayer=unavailable_devicecontext_PushLayer,
    .InvalidateEffectInputRectangle=unavailable_devicecontext_InvalidateEffectInputRectangle,
    .GetEffectInvalidRectangleCount=unavailable_devicecontext_GetEffectInvalidRectangleCount,
    .GetEffectInvalidRectangles=unavailable_devicecontext_GetEffectInvalidRectangles,
    .GetEffectRequiredInputRectangles=unavailable_devicecontext_GetEffectRequiredInputRectangles,
    .FillOpacityMask=unavailable_devicecontext_FillOpacityMask,
};

static const ID2D1Bitmap1Vtbl bitmap_vtable={
    .Base={
        .Base={.Base=RESOURCE_VTABLE},
        .GetSize=AGGREGATE_SLOT(D2D1_SIZE_F,ID2D1Bitmap,bitmap_size),
        .GetPixelSize=AGGREGATE_SLOT(D2D1_SIZE_U,ID2D1Bitmap,bitmap_pixels),
        .GetPixelFormat=AGGREGATE_SLOT(D2D1_PIXEL_FORMAT,ID2D1Bitmap,bitmap_format),
        .GetDpi=bitmap_dpi,
        .CopyFromBitmap=bitmap_copy,
        .CopyFromRenderTarget=bitmap_copy_target,
        .CopyFromMemory=bitmap_write,
    },
    .GetColorContext=bitmap_color_context,
    .GetOptions=bitmap_options,
    .GetSurface=bitmap_surface,
    .Map=bitmap_map,
    .Unmap=bitmap_unmap,
};

static const ID2D1SolidColorBrushVtbl brush_vtable={
    .Base={
        .Base=RESOURCE_VTABLE,
        .SetOpacity=brush_set_opacity,
        .SetTransform=brush_set_transform,
        .GetOpacity=brush_get_opacity,
        .GetTransform=brush_get_transform,
    },
    .SetColor=brush_set_color,
    .GetColor=AGGREGATE_SLOT(D2D1_COLOR_F,ID2D1SolidColorBrush,brush_get_color),
};

#undef RESOURCE_VTABLE
#undef OBJECT_VTABLE
#undef AGGREGATE_SLOT
