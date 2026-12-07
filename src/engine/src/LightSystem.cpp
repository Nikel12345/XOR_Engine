#include "PCH.h"
#include "LightSystem.h"
#include "BaseComponents.h"
#include "ObjectManager.h"

void LightSystem::Tick(ObjectManager* om, SceneData* scene)
{
	om->ForEach<SpotLightComponent>(scene, [](SpotLightComponent& light) { light.light_data.ResolveDistance(); });
	om->ForEach<SphereLightComponent>(scene, [](SphereLightComponent& light) { light.light_data.ResolveDistance(); });
}
