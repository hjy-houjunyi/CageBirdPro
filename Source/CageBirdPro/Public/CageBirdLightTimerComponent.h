#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CageBirdProTypes.h"
#include "CageBirdLightTimerComponent.generated.h"

class ACageBirdGameManager;

UCLASS(ClassGroup = (CageBird), meta = (BlueprintSpawnableComponent))
class CAGEBIRDPRO_API UCageBirdLightTimerComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void TickTimers(float DeltaTime);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void RequestSwitchLight();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void ExecuteSwitchNow();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void GreenOneRoomIfRed();

    UFUNCTION(BlueprintCallable, Category="CageBird|Timer")
    void RequestSwitchLightForRoom(bool bRoomA);

    // C++ overload for RequestSwitchLightForRoom; UHT does not allow a second
    // UFUNCTION with the same name as the existing GreenOneRoomIfRed().
    void GreenOneRoomIfRed(bool bRoomA);

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    bool IsAnyNailHoldInGraceWindow() const;

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void AllowCurrentHoldFinish();

    UFUNCTION(BlueprintCallable, Category = "CageBird|Timer")
    void PlayCooldownPulseAndLowTone(float RemainingSeconds);

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "CageBird|Refs")
    TObjectPtr<ACageBirdGameManager> Manager;

    UPROPERTY(BlueprintReadOnly, Category = "CageBird|Timer")
    bool bBufferedSwitch = false;

protected:
    UFUNCTION(BlueprintImplementableEvent, Category="CageBird|Feedback")
    void OnCooldownPulse(float RemainingSeconds);

    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
};
