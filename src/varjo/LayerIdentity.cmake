# The layer's identity (IF-01, IF-10), the single source of these names.
# src/varjo/CMakeLists.txt (layer code and manifest) and varjo-openxr/CMakeLists.txt
# (the bench, which reports whether the layer is in its chain) both include this file;
# openxr-integration-dev's registration and the CI layer check take the names from here.
set(SRXR_LAYER_NAME "XR_APILAYER_SIMRACINGXR_framehook")
set(SRXR_LAYER_DISABLE_ENV "DISABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK")
set(SRXR_LAYER_ENABLE_ENV "ENABLE_XR_APILAYER_SIMRACINGXR_FRAMEHOOK")
