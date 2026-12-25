#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "CageBirdInteractable.generated.h"

UINTERFACE(MinimalAPI)
class UCageBirdInteractable : public UInterface
{
    GENERATED_BODY()
};

class CAGEBIRDPRO_API ICageBirdInteractable
{
    GENERATED_BODY()

public:
    virtual FString GetPromptText(bool bPlayerA) const = 0;

    virtual void Interact(bool bPlayerA) = 0;

    virtual float GetHoldTime() const { return 0.0f; }

    virtual void CancelHold() {}

    virtual void CompleteHold(bool bPlayerA) {}
};
