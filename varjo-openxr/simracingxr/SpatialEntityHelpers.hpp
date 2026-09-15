#pragma once

#include <openxr/openxr.h>
#include "IRenderer.hpp"

#define LOCAL_LOAD_XR_FUNCTION(instance, function)                                                             \
    do {                                                                                                       \
        static_assert(std::is_same<decltype(function), PFN_##function>::value);                                \
        XRCHECK(xrGetInstanceProcAddr(instance, #function, reinterpret_cast<PFN_xrVoidFunction*>(&function))); \
    } while (false)

/**
 * This class wraps the spatial entity functionality to keep clutter in main manageable
 */
struct SpatialEntityHelper {
    SpatialEntityHelper(XrInstance instance, XrSession session, XrSpace baseSpace)
        : m_baseSpace(baseSpace)
        , m_instance(instance)
        , m_session(session)
    {
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialContextAsyncEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialContextCompleteEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrDestroySpatialContextEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrEnumerateSpatialCapabilitiesEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrEnumerateSpatialCapabilityComponentTypesEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrEnumerateSpatialCapabilityFeaturesEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialDiscoverySnapshotAsyncEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialDiscoverySnapshotCompleteEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialUpdateSnapshotEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrDestroySpatialSnapshotEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrQuerySpatialComponentDataEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrDestroySpatialEntityEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialEntityFromIdEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCreateSpatialAnchorEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrPollFutureEXT);
        LOCAL_LOAD_XR_FUNCTION(instance, xrCancelFutureEXT);
    }

    PFN_xrPollFutureEXT xrPollFutureEXT = nullptr;
    PFN_xrCancelFutureEXT xrCancelFutureEXT = nullptr;
    PFN_xrCreateSpatialContextAsyncEXT xrCreateSpatialContextAsyncEXT = nullptr;
    PFN_xrCreateSpatialContextCompleteEXT xrCreateSpatialContextCompleteEXT = nullptr;
    PFN_xrDestroySpatialContextEXT xrDestroySpatialContextEXT = nullptr;
    PFN_xrEnumerateSpatialCapabilitiesEXT xrEnumerateSpatialCapabilitiesEXT = nullptr;
    PFN_xrEnumerateSpatialCapabilityComponentTypesEXT xrEnumerateSpatialCapabilityComponentTypesEXT = nullptr;
    PFN_xrEnumerateSpatialCapabilityFeaturesEXT xrEnumerateSpatialCapabilityFeaturesEXT = nullptr;
    PFN_xrCreateSpatialDiscoverySnapshotAsyncEXT xrCreateSpatialDiscoverySnapshotAsyncEXT = nullptr;
    PFN_xrCreateSpatialDiscoverySnapshotCompleteEXT xrCreateSpatialDiscoverySnapshotCompleteEXT = nullptr;
    PFN_xrCreateSpatialUpdateSnapshotEXT xrCreateSpatialUpdateSnapshotEXT = nullptr;
    PFN_xrQuerySpatialComponentDataEXT xrQuerySpatialComponentDataEXT = nullptr;
    PFN_xrDestroySpatialEntityEXT xrDestroySpatialEntityEXT = nullptr;
    PFN_xrCreateSpatialEntityFromIdEXT xrCreateSpatialEntityFromIdEXT = nullptr;
    PFN_xrCreateSpatialAnchorEXT xrCreateSpatialAnchorEXT = nullptr;
    PFN_xrDestroySpatialSnapshotEXT xrDestroySpatialSnapshotEXT = nullptr;

    XrSpace m_baseSpace;
    XrInstance m_instance;
    XrSession m_session;

    std::vector<XrSpatialEntityEXT> m_anchors;
    std::vector<XrSpatialEntityEXT> m_markers;

    // Create a spatial context with anchors and/or markers. Does not do async in practice but waits until ready.
    XrSpatialContextEXT createSpatialContext(const bool doAnchors, const bool doMarkers) const;

    // Do spatial discovery of the objects. Does not do async in practice but waits until ready.
    void doSpatialDiscovery(XrSpatialContextEXT context, XrTime timestamp);

    // Do update of the object parameters. This uses normal client space as reference for poses
    void getUpdatedPoses(XrSpatialContextEXT context, XrTime timestamp, std::vector<XrPosef>& outAnchorPoses, std::vector<XrPosef>& outMarkerPoses);

    // Create a new anchor 1m in front of the headset
    void createAnchor(XrSpatialContextEXT context, const XrSpace& space, const XrPosef& pose, const XrTime time);

    void destroyAnchors(XrSpatialContextEXT context);

    void destroyContext(XrSpatialContextEXT context) const;
};

#undef LOCAL_LOAD_XR_FUNCTION
