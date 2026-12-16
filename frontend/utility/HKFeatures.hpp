#pragma once

#include <OBSApp.hpp>

// User-switchable HK features (Settings > General > Features).
// Both default to enabled so existing installs behave exactly as before.
namespace HKFeatures {

inline bool Get(const char *key)
{
	config_t *config = App()->GetUserConfig();
	if (!config || !config_has_user_value(config, "BasicWindow", key)) {
		return true;
	}
	return config_get_bool(config, "BasicWindow", key);
}

// When off, the canvas size is fixed: no size selector in the workspace panel
// and no size prompt when starting a stream or a recording.
inline bool ResolutionControl()
{
	return Get("FeatureResolutionControl");
}

// When off, the scene hide/show controls are not shown and every scene is listed.
inline bool SceneHiding()
{
	return Get("FeatureSceneHiding");
}

} // namespace HKFeatures
