#include "acgv/vision/geometry.hpp"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <variant>
using namespace acgv;
using namespace acgv::profile;
using namespace acgv::vision;
static void eq(PixelRect r,int x,int y,int w,int h){assert(r.x==x&&r.y==y&&r.width==w&&r.height==h);}
static void sz(PixelSize r,int w,int h){assert(r.width==w&&r.height==h);}
int main(){
 int cases=0;
 GameProfile p; TemplateDefinition t; t.referenceFrame.displaySize={1920,1080};t.referenceActiveSize={1920,1080};t.sourceRoiPx={100,200,40,30};
 auto g=makeAnalysisGeometry(p,t,{1919,1079},Phase::Dense,7);assert(isSuccess(g));
 auto a=std::get<AnalysisGeometry>(g);sz(a.analysisSize,1919,1079);eq(a.sourceSearchRect,0,0,1919,1079);assert(a.formatEpoch==7);++cases;
 p.activeRegionNormalized=NormalizedRect{0,.25,1,.5};
 g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(isSuccess(g)); a=std::get<AnalysisGeometry>(g);eq(a.activeRect,0,270,1920,540);eq(a.sourceSearchRect,0,0,1920,1080);++cases;
 t.searchRoiNormalized=NormalizedRect{.25,.25,.5,.5};g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(isSuccess(g));eq(std::get<AnalysisGeometry>(g).sourceSearchRect,480,270,960,540);++cases;
 SearchAnchor anch; anch.region=AnchorRegion::Active;anch.units=AnchorUnits::Normalized;anch.xAnchor=XAnchor::Center;anch.yAnchor=YAnchor::Bottom;anch.width=.5;anch.height=.5;
 t.searchRoiNormalized.reset();t.searchAnchor=anch;g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(isSuccess(g));eq(std::get<AnalysisGeometry>(g).sourceSearchRect,480,540,960,270);++cases;
 t.searchRoiNormalized=NormalizedRect{0,0,1,1};g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(!isSuccess(g));++cases;
 t.searchRoiNormalized.reset();t.searchAnchor->offsetX=1.2;g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(!isSuccess(g));++cases;
 t.searchAnchor->offsetX=-.5;g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(isSuccess(g));assert(std::get<AnalysisGeometry>(g).searchClipped);eq(std::get<AnalysisGeometry>(g).sourceSearchRect,0,540,480,270);++cases;
 t.searchAnchor.reset();p.analysis.coarse={SpatialMode::MaxFit,1280,720};g=makeAnalysisGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(g));a=std::get<AnalysisGeometry>(g);sz(a.analysisSize,1280,720);++cases;
 p.analysis.coarse={SpatialMode::MaxFit,1279,720};g=makeAnalysisGeometry(p,t,{3841,2161},Phase::Coarse);assert(isSuccess(g));a=std::get<AnalysisGeometry>(g);sz(a.analysisSize,1279,719);assert(a.scaleX!=a.scaleY);++cases;
 p.analysis.refine={SpatialMode::Native,{},{}};g=makeAnalysisGeometry(p,t,{3841,2161},Phase::Refine);assert(isSuccess(g));sz(std::get<AnalysisGeometry>(g).analysisSize,3841,2161);++cases;
 t.searchRoiNormalized=NormalizedRect{.25,.25,.5,.5};g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense);assert(isSuccess(g));a=std::get<AnalysisGeometry>(g);eq(a.analysisSearchRect,480,270,960,540);
 auto b=analysisBBoxToSource(a,{480,270,40,30});assert(isSuccess(b));eq(std::get<PixelRect>(b),480,270,40,30);++cases;
 t.searchRoiNormalized.reset();p.analysis.coarse={SpatialMode::MaxFit,1280,720};g=makeAnalysisGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(g));a=std::get<AnalysisGeometry>(g);b=analysisBBoxToSource(a,{100,30,100,100});assert(isSuccess(b));eq(std::get<PixelRect>(b),300,90,300,300);++cases;
 b=analysisBBoxToSource(a,{-1,1,1,1});assert(!isSuccess(b));++cases;
 p.analysis.coarse={SpatialMode::MaxFit,1,1};g=makeAnalysisGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(g));sz(std::get<AnalysisGeometry>(g).analysisSize,1,1);++cases;
 p.analysis.coarse={SpatialMode::MaxFit,{},{}};g=makeAnalysisGeometry(p,t,{3840,2160},Phase::Coarse);assert(!isSuccess(g));++cases;
 p.analysis.coarse={SpatialMode::Native,1280,{}};g=makeAnalysisGeometry(p,t,{3840,2160},Phase::Coarse);assert(!isSuccess(g));++cases;
 p.analysis.coarse={SpatialMode::MaxFit,1280,720};
 t.scaleMode=ScaleMode::ReferenceSize;t.scaleBasis=ScaleBasis::Source;
 auto plan=planTemplateGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(plan));
 sz(std::get<TemplateGeometry>(plan).candidates.at(0).sourceSize,80,60);sz(std::get<TemplateGeometry>(plan).candidates.at(0).analysisSize,27,20);++cases;
 t.scaleMode=ScaleMode::MultiScale;t.scales={1,0.5,2,2};plan=planTemplateGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(plan));assert(std::get<TemplateGeometry>(plan).candidates.size()==3);++cases;
 plan=planTemplateGeometry(p,t,{3440,2160},Phase::Coarse);assert(!isSuccess(plan));++cases;
 t.scaleMode=ScaleMode::Fixed;t.scales={1};plan=planTemplateGeometry(p,t,{3440,2160},Phase::Coarse);assert(isSuccess(plan));++cases;
 t.scaleMode=ScaleMode::ReferenceSize;t.scaleBasis=ScaleBasis::Active;t.referenceActiveSize={1920,540};plan=planTemplateGeometry(p,t,{3840,2160},Phase::Coarse);assert(isSuccess(plan));sz(std::get<TemplateGeometry>(plan).candidates[0].sourceSize,80,60);++cases;
 t.scaleMode=ScaleMode::MultiScale;t.scaleBasis=ScaleBasis::Source;t.scales={1e-12};plan=planTemplateGeometry(p,t,{3840,2160},Phase::Coarse);assert(!isSuccess(plan));++cases;
 Affine2d gui{.5,0,100,0,.5,50};auto roi=guiSelectionToSource({1920,1080},gui,{125,100},{150,140});assert(isSuccess(roi));eq(std::get<PixelRect>(roi),50,100,50,80);++cases;
 roi=guiSelectionToSource({1920,1080},gui,{150,140},{125,100});assert(isSuccess(roi));eq(std::get<PixelRect>(roi),50,100,50,80);++cases;
 roi=guiSelectionToSource({1920,1080},{0,-1,1080,1,0,0},{980,100},{880,200});assert(isSuccess(roi));eq(std::get<PixelRect>(roi),100,100,100,100);++cases;
 roi=guiSelectionToSource({1920,1080},{0,0,0,0,0,0},{0,0},{1,1});assert(!isSuccess(roi));++cases;
 roi=guiSelectionToSource({1920,1080},gui,{-1e20,-1e20},{-1e18,-1e18});assert(!isSuccess(roi));++cases;
 GeometryLimits cap;cap.maxAnalysisPixels=1000;g=makeAnalysisGeometry(p,t,{1920,1080},Phase::Dense,0,cap);assert(!isSuccess(g));++cases;
 std::cout << "geometry checks passed: "<<cases<<"\n";
}
