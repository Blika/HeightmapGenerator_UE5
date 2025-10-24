// Copyright Epic Games, Inc. All Rights Reserved.

#include "HeightmapGeneratorBPLibrary.h"
#include "HeightmapGenerator.h"

#include "Editor.h"
#include "Engine/World.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Kismet/GameplayStatics.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/Paths.h"
#include "HAL/PlatformFilemanager.h"
#include "Engine/Engine.h"
#include "Editor/UnrealEdEngine.h"
#include "UnrealEdGlobals.h"
#include "Engine/Selection.h"
#include "Async/Async.h"

TArray<AStaticMeshActor*> UHeightmapGeneratorBPLibrary::TerrainMeshes;
FVector UHeightmapGeneratorBPLibrary::MinBounds;
FVector UHeightmapGeneratorBPLibrary::MaxBounds;
TArray<AActor*> UHeightmapGeneratorBPLibrary::ActorsToIgnore;
TArray<int32> UHeightmapGeneratorBPLibrary::HeightData;
TArray<FTraceHandle> UHeightmapGeneratorBPLibrary::TraceHandles;
int32 UHeightmapGeneratorBPLibrary::TotalTraces = 0;
int32 UHeightmapGeneratorBPLibrary::CompletedTraces = 0;
bool UHeightmapGeneratorBPLibrary::bIsGenerating = false;
bool UHeightmapGeneratorBPLibrary::bGenerationComplete = false;
int32 UHeightmapGeneratorBPLibrary::CurrentBatch = 0;
int32 UHeightmapGeneratorBPLibrary::TotalBatches = 0;
int32 UHeightmapGeneratorBPLibrary::BatchSize = 10000;
TArray<FTraceHandle> UHeightmapGeneratorBPLibrary::CurrentBatchHandles;
int32 UHeightmapGeneratorBPLibrary::ResolutionX = 0;
int32 UHeightmapGeneratorBPLibrary::ResolutionY = 0;
int32 UHeightmapGeneratorBPLibrary::CurrentBatchCompleted = 0;

UHeightmapGeneratorBPLibrary::UHeightmapGeneratorBPLibrary(const FObjectInitializer& ObjectInitializer): Super(ObjectInitializer){

}
void UHeightmapGeneratorBPLibrary::CreateHeightmapFromSelectionAsync(const FString& MaterialName, int32 ResolutionX1, int32 ResolutionY1){
    if(bIsGenerating){
        UE_LOG(LogTemp, Warning, TEXT("Heightmap generation already in progress!"));
        return;
    }
	UHeightmapGeneratorBPLibrary::ResolutionX = ResolutionX1;
	UHeightmapGeneratorBPLibrary::ResolutionY = ResolutionY1;
    bIsGenerating = true;
    bGenerationComplete = false;
    HeightData.Empty();
    TraceHandles.Empty();
    TotalTraces = 0;
    CompletedTraces = 0;
    TerrainMeshes.Empty();
    ActorsToIgnore.Empty();
    UE_LOG(LogTemp, Display, TEXT("Starting async heightmap generation..."));
    USelection* SelectedActors = GEditor->GetSelectedActors();
    TArray<AActor*> SelectedActorList;
    SelectedActors->GetSelectedObjects<AActor>(SelectedActorList);
    UE_LOG(LogTemp, Display, TEXT("Selected in editor: %d items"), SelectedActorList.Num());
    for(AActor* Actor : SelectedActorList){
        AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor);
        if(MeshActor && MeshActor->GetStaticMeshComponent()){
            UStaticMeshComponent* MeshComp = MeshActor->GetStaticMeshComponent();
            if(MeshComp->GetNumMaterials() > 0){
                UMaterialInterface* Material = MeshComp->GetMaterial(0);
                if(Material && Material->GetName().Contains(MaterialName)){
                    TerrainMeshes.Add(MeshActor);
                }
            }
        }
    }
    UE_LOG(LogTemp, Display, TEXT("Found %d terrain meshes"), TerrainMeshes.Num());
    if(TerrainMeshes.Num() == 0){
        UE_LOG(LogTemp, Error, TEXT("No terrain meshes found!"));
        bIsGenerating = false;
        return;
    }
    MinBounds = FVector(FLT_MAX, FLT_MAX, FLT_MAX);
    MaxBounds = FVector(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for(AStaticMeshActor* Mesh : TerrainMeshes){
        FVector Origin, Extent;
        Mesh->GetActorBounds(false, Origin, Extent);
        MinBounds.X = FMath::Min(MinBounds.X, Origin.X - Extent.X);
        MinBounds.Y = FMath::Min(MinBounds.Y, Origin.Y - Extent.Y);
        MinBounds.Z = FMath::Min(MinBounds.Z, Origin.Z - Extent.Z);
        MaxBounds.X = FMath::Max(MaxBounds.X, Origin.X + Extent.X);
        MaxBounds.Y = FMath::Max(MaxBounds.Y, Origin.Y + Extent.Y);
        MaxBounds.Z = FMath::Max(MaxBounds.Z, Origin.Z + Extent.Z);
    }
    UE_LOG(LogTemp, Display, TEXT("Terrain bounds: %.0f x %.0f units"), MaxBounds.X - MinBounds.X, MaxBounds.Y - MinBounds.Y);
    UE_LOG(LogTemp, Display, TEXT("Using %dx%d resolution"), ResolutionX, ResolutionY);
    UWorld* World = GEditor->GetEditorWorldContext().World();
    if(!World){
        UE_LOG(LogTemp, Error, TEXT("Failed to get editor world!"));
        bIsGenerating = false;
        return;
    }
    TArray<AActor*> AllActors;
    UGameplayStatics::GetAllActorsOfClass(World, AActor::StaticClass(), AllActors);
    for(AActor* Actor : AllActors){
        if(!TerrainMeshes.Contains(Cast<AStaticMeshActor>(Actor))){
            ActorsToIgnore.Add(Actor);
        }
    }
    UE_LOG(LogTemp, Display, TEXT("Ignoring %d non-terrain actors"), ActorsToIgnore.Num());
    HeightData.SetNum(ResolutionX * ResolutionY);
    FCollisionQueryParams CollisionParams;
    CollisionParams.AddIgnoredActors(ActorsToIgnore);
    TotalTraces = ResolutionX * ResolutionY;
    TraceHandles.Reserve(TotalTraces);
	TotalBatches = FMath::CeilToInt((float)TotalTraces / BatchSize);
	CurrentBatch = 0;
	UE_LOG(LogTemp, Display, TEXT("Processing %d traces in %d batches of %d"), TotalTraces, TotalBatches, BatchSize);
	StartNextBatch();
}

void UHeightmapGeneratorBPLibrary::StartNextBatch(){
    if(CurrentBatch >= TotalBatches){
        bIsGenerating = false;
        bGenerationComplete = true;
        UE_LOG(LogTemp, Display, TEXT("All batches complete!"));
        return;
    }
    CurrentBatchHandles.Empty();
    CurrentBatchCompleted = 0;
    int32 BatchStart = CurrentBatch * BatchSize;
    int32 BatchEnd = FMath::Min(BatchStart + BatchSize, TotalTraces);
    UE_LOG(LogTemp, Display, TEXT("Starting batch %d/%d (traces %d-%d)"), CurrentBatch + 1, TotalBatches, BatchStart, BatchEnd);
    UWorld* World = GEditor->GetEditorWorldContext().World();
    FCollisionQueryParams CollisionParams;
    CollisionParams.AddIgnoredActors(ActorsToIgnore);
    for(int32 i = BatchStart; i < BatchEnd; i++){
        int32 Y = i / ResolutionX;
        int32 X = i % ResolutionX;
        float WorldX = MinBounds.X + (X / float(ResolutionX - 1)) * (MaxBounds.X - MinBounds.X);
        float WorldY = MinBounds.Y + (Y / float(ResolutionY - 1)) * (MaxBounds.Y - MinBounds.Y);
        FVector Start(WorldX, WorldY, MaxBounds.Z + 10000);
        FVector End(WorldX, WorldY, MinBounds.Z - 10000);
        FTraceDelegate TraceDelegate;
        TraceDelegate.BindStatic(&UHeightmapGeneratorBPLibrary::OnAsyncTraceComplete);
        
        FTraceHandle TraceHandle = World->AsyncLineTraceByChannel(
            EAsyncTraceType::Single,
            Start,
            End,
            ECC_Visibility,
            CollisionParams,
            FCollisionResponseParams::DefaultResponseParam,
            &TraceDelegate
        );
        CurrentBatchHandles.Add(TraceHandle);
    }
    CurrentBatch++;
}

void UHeightmapGeneratorBPLibrary::ProcessCurrentBatch(){
    if(!bIsGenerating) return;
    int32 BatchCompleted = 0;
    for(const FTraceHandle& Handle : CurrentBatchHandles){
        if(Handle._Data.FrameNumber != 0){
            BatchCompleted++;
        }
    }
    float BatchProgress = (BatchCompleted / float(CurrentBatchHandles.Num())) * 100.0f;
    float TotalProgress = ((CurrentBatch - 1) * BatchSize + BatchCompleted) / float(TotalTraces) * 100.0f;
    UE_LOG(LogTemp, Display, TEXT("Batch %d: %.1f%% | Total: %.1f%%"), CurrentBatch, BatchProgress, TotalProgress);
    if(BatchCompleted >= CurrentBatchHandles.Num()){
        StartNextBatch();
    }
}

void UHeightmapGeneratorBPLibrary::OnAsyncTraceComplete(const FTraceHandle& TraceHandle, FTraceDatum& TraceData){
    if(!bIsGenerating) return;
    int32 BatchIndex = -1;
    for(int32 i = 0; i < CurrentBatchHandles.Num(); i++){
        if(CurrentBatchHandles[i] == TraceHandle) {
            BatchIndex = i;
            break;
        }
    }
    if (BatchIndex != -1){
        int32 GlobalIndex = (CurrentBatch - 1) * BatchSize + BatchIndex;
        if (TraceData.OutHits.Num() > 0){
            FHitResult& Hit = TraceData.OutHits[0];
            AActor* HitActor = Hit.GetActor();
            AStaticMeshActor* HitMeshActor = Cast<AStaticMeshActor>(HitActor);
            
            if (HitMeshActor && TerrainMeshes.Contains(HitMeshActor)){
                float HeightRatio = (Hit.Location.Z - MinBounds.Z) / (MaxBounds.Z - MinBounds.Z);
                HeightRatio = FMath::Clamp(HeightRatio, 0.0f, 1.0f);
                HeightData[GlobalIndex] = static_cast<int32>(HeightRatio * 65535.0f);
            }else{
                HeightData[GlobalIndex] = 0;
            }
        }else{
            HeightData[GlobalIndex] = 0;
        }
    }
    CurrentBatchCompleted++;
    CompletedTraces++;
    if(CompletedTraces % 1000 == 0){
        float Progress = (CompletedTraces / float(TotalTraces)) * 100.0f;
        UE_LOG(LogTemp, Display, TEXT("Progress: %.1f%% (%d/%d)"), Progress, CompletedTraces, TotalTraces);
    }
    if(CurrentBatchCompleted >= CurrentBatchHandles.Num()){
        UE_LOG(LogTemp, Display, TEXT("Batch %d complete!"), CurrentBatch);
        StartNextBatch();
    }
}

bool UHeightmapGeneratorBPLibrary::IsHeightmapGenerationComplete(){
    return bGenerationComplete;
}

TArray<int32> UHeightmapGeneratorBPLibrary::GetGeneratedHeightmapData(){
    if(bGenerationComplete){
        bGenerationComplete = false;
        return HeightData;
    }
    return TArray<int32>();
}
