#include "OceanLocalDispatch.h"

#include "Engine/TextureRenderTarget2D.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "ShaderParameterStruct.h"
#include "TextureResource.h"

class FLocalWaterMoveCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FLocalWaterMoveCS);
    SHADER_USE_PARAMETER_STRUCT(FLocalWaterMoveCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(FIntPoint, OriginDelta)
        SHADER_PARAMETER(FVector2f, ShipOffset)
        SHADER_PARAMETER(FVector2f, Heading)
        SHADER_PARAMETER(FVector2f, HalfExtent)
        SHADER_PARAMETER(float, ShipDisturbance)
        SHADER_PARAMETER(float, CellSize)
        SHADER_PARAMETER(uint32, Resolution)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PreviousState)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, MovedOutput)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, ObstacleOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FLocalWaterPropagateCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FLocalWaterPropagateCS);
    SHADER_USE_PARAMETER_STRUCT(FLocalWaterPropagateCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, Resolution)
        SHADER_PARAMETER(float, DeltaSeconds)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, MovedState)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, ObstacleInput)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, PropagatedOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

class FLocalWaterGradientCS : public FGlobalShader
{
    DECLARE_GLOBAL_SHADER(FLocalWaterGradientCS);
    SHADER_USE_PARAMETER_STRUCT(FLocalWaterGradientCS, FGlobalShader);
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(uint32, Resolution)
        SHADER_PARAMETER(float, CellSize)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, PropagatedState)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, LocalWaterOutput)
    END_SHADER_PARAMETER_STRUCT()
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }
};

IMPLEMENT_GLOBAL_SHADER(FLocalWaterMoveCS, "/NavalOceanFFT/OceanLocal.usf", "MoveAndMaskCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FLocalWaterPropagateCS, "/NavalOceanFFT/OceanLocal.usf", "PropagateCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FLocalWaterGradientCS, "/NavalOceanFFT/OceanLocal.usf", "GradientCS", SF_Compute);

void FOceanLocalDispatch::Execute(UTextureRenderTarget2D* Previous, UTextureRenderTarget2D* Output,
    FIntPoint OriginDelta, FVector2f ShipOffset, FVector2f Heading, FVector2f HalfExtent,
    float ShipDisturbance, float DeltaSeconds)
{
    if (!Previous || !Output) return;
    FTextureRenderTargetResource* PrevResource = Previous->GameThread_GetRenderTargetResource();
    FTextureRenderTargetResource* OutResource = Output->GameThread_GetRenderTargetResource();
    ENQUEUE_RENDER_COMMAND(NavalLocalWater)([=](FRHICommandListImmediate& RHICmdList)
    {
        if (!PrevResource || !OutResource) return;
        FRDGBuilder Graph(RHICmdList);
        FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIShaderPlatform);
        const FIntPoint Size(Resolution, Resolution);
        const FIntVector Groups(Resolution / 16, Resolution / 16, 1);
        const ETextureCreateFlags Flags = TexCreate_ShaderResource | TexCreate_UAV;
        const FRDGTextureDesc StateDesc = FRDGTextureDesc::Create2D(Size, PF_G32R32F, FClearValueBinding::None, Flags);
        FRDGTextureRef Moved = Graph.CreateTexture(StateDesc, TEXT("LocalWater.Scrolled"));
        FRDGTextureRef Propagated = Graph.CreateTexture(StateDesc, TEXT("LocalWater.Propagated"));
        FRDGTextureRef Obstacle = Graph.CreateTexture(
            FRDGTextureDesc::Create2D(Size, PF_R32_FLOAT, FClearValueBinding::None, Flags), TEXT("LocalWater.Obstacle"));
        FRDGTextureRef Out = RegisterExternalTexture(Graph, OutResource->GetRenderTargetTexture(), TEXT("LocalWater.Current"));

        auto* Move = Graph.AllocParameters<FLocalWaterMoveCS::FParameters>();
        Move->OriginDelta = OriginDelta;
        Move->ShipOffset = ShipOffset;
        Move->Heading = Heading;
        Move->HalfExtent = HalfExtent;
        Move->ShipDisturbance = ShipDisturbance;
        Move->CellSize = CellSize;
        Move->Resolution = Resolution;
        Move->PreviousState = RegisterExternalTexture(Graph, PrevResource->GetRenderTargetTexture(), TEXT("LocalWater.Previous"));
        Move->MovedOutput = Graph.CreateUAV(Moved);
        Move->ObstacleOutput = Graph.CreateUAV(Obstacle);
        FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("LocalWater.ScrollAndMasks"),
            TShaderMapRef<FLocalWaterMoveCS>(ShaderMap), Move, Groups);

        auto* Step = Graph.AllocParameters<FLocalWaterPropagateCS::FParameters>();
        Step->Resolution = Resolution;
        Step->DeltaSeconds = DeltaSeconds;
        Step->MovedState = Moved;
        Step->ObstacleInput = Obstacle;
        Step->PropagatedOutput = Graph.CreateUAV(Propagated);
        FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("LocalWater.Propagate"),
            TShaderMapRef<FLocalWaterPropagateCS>(ShaderMap), Step, Groups);

        auto* Grad = Graph.AllocParameters<FLocalWaterGradientCS::FParameters>();
        Grad->Resolution = Resolution;
        Grad->CellSize = CellSize;
        Grad->PropagatedState = Propagated;
        Grad->LocalWaterOutput = Graph.CreateUAV(Out);
        FComputeShaderUtils::AddPass(Graph, RDG_EVENT_NAME("LocalWater.Gradient"),
            TShaderMapRef<FLocalWaterGradientCS>(ShaderMap), Grad, Groups);
        Graph.SetTextureAccessFinal(Out, ERHIAccess::SRVMask);
        Graph.Execute();
    });
}
