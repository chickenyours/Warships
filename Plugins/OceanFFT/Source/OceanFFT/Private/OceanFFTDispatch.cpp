#include "OceanFFTDispatch.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "TextureResource.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "GenerateMips.h"
#include "RenderingThread.h"

class FOceanEvolveCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FOceanEvolveCS);
    SHADER_USE_PARAMETER_STRUCT(FOceanEvolveCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(float, SimulationTime)
        SHADER_PARAMETER(float, PatchLength)
        SHADER_PARAMETER(float, WaterDepth)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InitialSpectrum)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, SpectrumOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FOceanTransformCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FOceanTransformCS);
    SHADER_USE_PARAMETER_STRUCT(FOceanTransformCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, TransformAxis)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, TransformInput)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, TransformOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FOceanResolveCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FOceanResolveCS);
    SHADER_USE_PARAMETER_STRUCT(FOceanResolveCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(float, PatchLength)
        SHADER_PARAMETER(float, ChoppyScale)
        SHADER_PARAMETER(float, FrameDelta)
        SHADER_PARAMETER(float, FoamFadeRate)
        SHADER_PARAMETER(float, FoamCoverage)
        SHADER_PARAMETER(float, SpatialUnitToMeters)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, SpatialInput)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PreviousGradient)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DisplacementOutput)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, GradientOutput)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, MomentsOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

IMPLEMENT_GLOBAL_SHADER(FOceanEvolveCS, "/NavalOceanFFT/OceanFFT.usf", "EvolveCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FOceanTransformCS, "/NavalOceanFFT/OceanFFT.usf", "TransformCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FOceanResolveCS, "/NavalOceanFFT/OceanFFT.usf", "ResolveCS", SF_Compute);

void FOceanFFTDispatch::Execute(const TArray<FOceanFFTBandDispatch>& Bands, float Time,
    float DeltaSeconds, float DepthMeters, float FoamFade, float FoamCoverage, float SpatialUnitToMeters)
{
    struct FRenderBand
    {
        FTextureResource* H0;
        FTextureRenderTargetResource* Displacement;
        FTextureRenderTargetResource* Gradient;
        FTextureRenderTargetResource* Previous;
        FTextureRenderTargetResource* Moments;
        float Length;
        float Choppy;
    };
    TArray<FRenderBand> Resources;
    for (const FOceanFFTBandDispatch& Band : Bands)
    {
        if (!Band.H0 || !Band.Displacement || !Band.Gradient || !Band.PreviousGradient || !Band.Moments) continue;
        Resources.Add({Band.H0->GetResource(), Band.Displacement->GameThread_GetRenderTargetResource(),
            Band.Gradient->GameThread_GetRenderTargetResource(), Band.PreviousGradient->GameThread_GetRenderTargetResource(),
            Band.Moments->GameThread_GetRenderTargetResource(),
            Band.PatchLengthMeters, Band.Choppiness});
    }
    ENQUEUE_RENDER_COMMAND(NavalOceanFFT)([Resources = MoveTemp(Resources), Time, DeltaSeconds, DepthMeters, FoamFade, FoamCoverage, SpatialUnitToMeters](FRHICommandListImmediate& RHICmdList)
    {
        FRDGBuilder GraphBuilder(RHICmdList);
        FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIShaderPlatform);
        const FRDGTextureDesc WorkDesc = FRDGTextureDesc::Create2D(FIntPoint(Resolution, Resolution),
            PF_A32B32G32R32F, FClearValueBinding::None, TexCreate_ShaderResource | TexCreate_UAV);
        for (const FRenderBand& Band : Resources)
        {
            if (!Band.H0 || !Band.H0->TextureRHI.IsValid() || !Band.Displacement || !Band.Gradient || !Band.Previous || !Band.Moments) continue;
            FRDGTextureRef H0 = RegisterExternalTexture(GraphBuilder, Band.H0->TextureRHI, TEXT("Ocean.H0"));
            FRDGTextureRef Displacement = RegisterExternalTexture(GraphBuilder, Band.Displacement->GetRenderTargetTexture(), TEXT("Ocean.Displacement"));
            FRDGTextureRef Gradient = RegisterExternalTexture(GraphBuilder, Band.Gradient->GetRenderTargetTexture(), TEXT("Ocean.Gradient"));
            FRDGTextureRef History = RegisterExternalTexture(GraphBuilder, Band.Previous->GetRenderTargetTexture(), TEXT("Ocean.History"));
            FRDGTextureRef Moments = RegisterExternalTexture(GraphBuilder, Band.Moments->GetRenderTargetTexture(), TEXT("Ocean.Moments"));
            FRDGTextureRef Frequency = GraphBuilder.CreateTexture(WorkDesc, TEXT("Ocean.Frequency"));
            FRDGTextureRef Row = GraphBuilder.CreateTexture(WorkDesc, TEXT("Ocean.RowIFFT"));
            FRDGTextureRef Spatial = GraphBuilder.CreateTexture(WorkDesc, TEXT("Ocean.Spatial"));
            auto* Evolve = GraphBuilder.AllocParameters<FOceanEvolveCS::FParameters>();
            Evolve->SimulationTime = Time;
            Evolve->PatchLength = Band.Length;
            Evolve->WaterDepth = DepthMeters;
            Evolve->InitialSpectrum = H0;
            Evolve->SpectrumOutput = GraphBuilder.CreateUAV(Frequency);
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean.Evolve %.0fm", Band.Length),
                TShaderMapRef<FOceanEvolveCS>(ShaderMap), Evolve, FIntVector(Resolution / 8, Resolution / 8, 1));
            for (uint32 Axis = 0; Axis < 2; ++Axis)
            {
                auto* FFT = GraphBuilder.AllocParameters<FOceanTransformCS::FParameters>();
                FFT->TransformAxis = Axis;
                FFT->TransformInput = Axis == 0 ? Frequency : Row;
                FFT->TransformOutput = GraphBuilder.CreateUAV(Axis == 0 ? Row : Spatial);
                FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean.IFFT axis=%u", Axis),
                    TShaderMapRef<FOceanTransformCS>(ShaderMap), FFT, FIntVector(Resolution, 1, 1));
            }
            auto* Resolve = GraphBuilder.AllocParameters<FOceanResolveCS::FParameters>();
            Resolve->PatchLength = Band.Length;
            Resolve->ChoppyScale = Band.Choppy;
            Resolve->FrameDelta = DeltaSeconds;
            Resolve->FoamFadeRate = FoamFade;
            Resolve->FoamCoverage = FoamCoverage;
            Resolve->SpatialUnitToMeters = SpatialUnitToMeters;
            Resolve->SpatialInput = Spatial;
            Resolve->PreviousGradient = History;
            Resolve->DisplacementOutput = GraphBuilder.CreateUAV(FRDGTextureUAVDesc(Displacement, 0));
            Resolve->GradientOutput = GraphBuilder.CreateUAV(FRDGTextureUAVDesc(Gradient, 0));
            Resolve->MomentsOutput = GraphBuilder.CreateUAV(FRDGTextureUAVDesc(Moments, 0));
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean.ResolveAndFoam"),
                TShaderMapRef<FOceanResolveCS>(ShaderMap), Resolve, FIntVector(Resolution / 8, Resolution / 8, 1));
            FGenerateMipsParams Mips;
            Mips.AddressU = AM_Wrap; Mips.AddressV = AM_Wrap;
            FGenerateMips::Execute(GraphBuilder, GMaxRHIFeatureLevel, Displacement, Mips);
            FGenerateMips::Execute(GraphBuilder, GMaxRHIFeatureLevel, Gradient, Mips);
            FGenerateMips::Execute(GraphBuilder, GMaxRHIFeatureLevel, Moments, Mips);
            GraphBuilder.SetTextureAccessFinal(Displacement, ERHIAccess::SRVMask);
            GraphBuilder.SetTextureAccessFinal(Gradient, ERHIAccess::SRVMask);
            GraphBuilder.SetTextureAccessFinal(Moments, ERHIAccess::SRVMask);
        }
        GraphBuilder.Execute();
    });
}
