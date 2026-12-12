#ifndef CORE_LIBS_PRX_LIBSCEFONT_INCLUDE_FONTGRAPHICS_HPP
#define CORE_LIBS_PRX_LIBSCEFONT_INCLUDE_FONTGRAPHICS_HPP

#include <cstdint>

#include "prx/libSceFont/include/Api.hpp"

namespace Font {

int OutlineVertexesInterfaceInit(void* interface, const void* first, const void* second, std::uint64_t count);

void SetGraphicsErrorCallback(GraphicsErrorCallback callback);
int ReportGraphicsError(int error);
int CreateGraphicsService(const FontMemory* memory, const FontGraphicsServiceParam* param, FontGraphicsService** service);
int DestroyGraphicsService(FontGraphicsService** service);
int GraphicsStructureSurfaceTexture(FontGraphicsDevice* device, const FontGraphicsSurface* surface, FontGraphicsSurfaceTexture** texture);
FontGraphicsSurface* GraphicsTextureRefersSurface(const FontGraphicsSurfaceTexture* texture);
int GraphicsRelease(void** object);
int GraphicsRegionInit(FontGraphicsRegion* region, float x, float y, float width, float height);
int GraphicsRegionInitCircular(FontGraphicsRegion* region, float centerX, float centerY, float outerRadius, float innerRadius);
int GraphicsRegionInitRoundish(FontGraphicsRegion* region, float x, float y, float width, float height, float outerRadius, float innerRadius, std::uint32_t flags);
int GraphicsFillMethodInit(FontGraphicsFillMethod* method, std::int32_t mode, std::int32_t type);
int GraphicsFillPlotInit(FontGraphicsFillPlot* plot, const FontGraphicsRegion* region);
int GraphicsFillPlotSetLayout(FontGraphicsFillPlot* plot, std::int32_t first, std::int32_t second);
int GraphicsFillPlotSetMapping(FontGraphicsFillPlot* plot, float first, float second, float third, float fourth);
int GraphicsFillRatesInit(FontGraphicsFillRates* rates, const FontGraphicsFill* fill, std::uint32_t effect);
int GraphicsFillRatesSetFillEffect(FontGraphicsFillRates* rates, const FontGraphicsFill* fill, std::uint32_t effect);
int GraphicsFillRatesSetLayout(FontGraphicsFillRates* rates, std::int32_t first, std::int32_t second);
int GraphicsFillRatesSetMapping(FontGraphicsFillRates* rates, float first, float second, float third, float fourth);
int GraphicsDrawupFillFlatColor(FontGraphicsFrame* graphicsObject, const void* color, void** output);
int GraphicsDrawupFillLinearGradient(FontGraphicsFrame* graphicsObject, std::uint32_t mode, const void* color1, const void* color2, void** output, float extent0, float extent1, float x0, float y0, float x1, float y1);
int GraphicsDrawupFillRadialGradient(FontGraphicsFrame* graphicsObject, std::uint32_t mode, const void* color1, const void* color2, void** output, float extent0, float extent1, float x0, float y0, float x1, float y1);
int GraphicsAppendGradientSegment(FontGraphicsFrame* graphicsObject, void* gradient, float position, const void* color);
int GraphicsDrawupFillTextureImageObject(FontGraphicsFrame* graphicsObject, const void* fillObject, std::uint32_t mode, void** output, float x, float y, float width, float height);
int GraphicsDrawupFillTexturePatternObject(FontGraphicsFrame* graphicsObject, const void* fillObject, std::uint32_t mode, std::uint32_t format, std::uint32_t select, std::uint32_t dimension1, std::uint32_t option1, std::uint32_t option2, std::uint32_t dimension2, void** output);
int GraphicsGetDeviceUsage(FontGraphicsDevice* device, FontGraphicsDeviceUsage* usage);
int GraphicsBeginFrame(FontGraphicsFrame* frame, std::uint64_t flags, FontGraphicsResource** resource);
int GraphicsEndFrame(FontGraphicsFrame* frame);
int GraphicsDrawingCancel(FontGraphicsFrame** frame);
int GraphicsDrawingFinish(FontGraphicsFrame** frame, FontGraphicsDevice* device);
int GraphicsExchangeResource(FontGraphicsResource* resource, FontGraphicsDesignResource* replacement, FontGraphicsDesignResource** previous);
int GraphicsRenderResource(FontGraphicsFrame* frame, FontGraphicsDesignResource* design, float x, float y, FontGraphicsResource** resource);
int GraphicsSetFramePolicy(FontGraphicsResource* resource, std::int32_t policy, std::uint32_t value);
int GraphicsSetupClipping(FontGraphicsResource* resource, const FontGraphicsRegion* region);
int GraphicsSetupColorRates(FontGraphicsResource* resource, float red, float green, float blue, float alpha);
int GraphicsSetupFillMethod(FontGraphicsResource* resource, const FontGraphicsFillMethod* method);
int GraphicsSetupFillRates(FontGraphicsResource* resource, const FontGraphicsFillRates* rates);
int GraphicsSetupGlyphFill(FontGraphicsResource* resource, const FontGraphicsFill* fill);
int GraphicsSetupGlyphFillPlot(FontGraphicsResource* resource, const FontGraphicsFillPlot* plot);
int GraphicsSetupHandleDefault(FontGraphicsResource* resource, std::uint64_t flags);
int GraphicsSetupLocation(FontGraphicsResource* resource, float x, float y);
int GraphicsSetupPositioning(FontGraphicsResource* resource, std::uint32_t flags, float x, float y);
int GraphicsSetupRotation(FontGraphicsResource* resource, float angle, float pivotX, float pivotY);
int GraphicsSetupScaling(FontGraphicsResource* resource, float scaleX, float scaleY, float pivotX, float pivotY);
int GraphicsSetupShapeFill(FontGraphicsResource* resource, const FontGraphicsFill* fill);
int GraphicsSetupShapeFillPlot(FontGraphicsResource* resource, const FontGraphicsFillPlot* plot);
int GraphicsUpdateClipping(FontGraphicsResource* resource, const FontGraphicsRegion* region);
int GraphicsUpdateColorRates(FontGraphicsResource* resource, float red, float green, float blue, float alpha);
int GraphicsUpdateFillMethod(FontGraphicsResource* resource, const FontGraphicsFillMethod* method);
int GraphicsUpdateFillRates(FontGraphicsResource* resource, const FontGraphicsFillRates* rates);
int GraphicsUpdateGlyphFill(FontGraphicsResource* resource, const FontGraphicsFill* fill);
int GraphicsUpdateGlyphFillPlot(FontGraphicsResource* resource, const FontGraphicsFillPlot* plot);
int GraphicsUpdateLocation(FontGraphicsResource* resource, float x, float y);
int GraphicsUpdatePositioning(FontGraphicsResource* resource, std::uint32_t flags, float x, float y);
int GraphicsUpdateRotation(FontGraphicsResource* resource, float angle, float pivotX, float pivotY);
int GraphicsUpdateScaling(FontGraphicsResource* resource, float scaleX, float scaleY, float pivotX, float pivotY);
int GraphicsUpdateShapeFill(FontGraphicsResource* resource, const FontGraphicsFill* fill);
int GraphicsUpdateShapeFillPlot(FontGraphicsResource* resource, const FontGraphicsFillPlot* plot);

}

#endif
