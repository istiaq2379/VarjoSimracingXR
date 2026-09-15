#include <thread>
#include <chrono>
#include <iostream>
#include "SpatialEntityHelpers.hpp"

XrSpatialContextEXT SpatialEntityHelper::createSpatialContext(const bool doAnchors, const bool doMarkers) const
{
    XrSpatialContextCreateInfoEXT info{XR_TYPE_SPATIAL_CONTEXT_CREATE_INFO_EXT, NULL};
    info.capabilityConfigCount = 0;
    std::vector<XrSpatialCapabilityConfigurationBaseHeaderEXT*> configs;

    XrSpatialCapabilityConfigurationAnchorEXT anchorConfig{XR_TYPE_SPATIAL_CAPABILITY_CONFIGURATION_ANCHOR_EXT, NULL};
    XrSpatialCapabilityConfigurationArucoMarkerEXT arucoConfig{XR_TYPE_SPATIAL_CAPABILITY_CONFIGURATION_ARUCO_MARKER_EXT, NULL};
    std::vector<XrSpatialComponentTypeEXT> anchorComponents = {XR_SPATIAL_COMPONENT_TYPE_ANCHOR_EXT};
    std::vector<XrSpatialComponentTypeEXT> markerComponents = {XR_SPATIAL_COMPONENT_TYPE_BOUNDED_2D_EXT, XR_SPATIAL_COMPONENT_TYPE_MARKER_EXT};
    // Anchors
    if (doAnchors) {
        anchorConfig.capability = XR_SPATIAL_CAPABILITY_ANCHOR_EXT;
        anchorConfig.enabledComponentCount = 1;
        anchorConfig.enabledComponents = anchorComponents.data();
        configs.push_back(reinterpret_cast<XrSpatialCapabilityConfigurationBaseHeaderEXT*>(&anchorConfig));
        info.capabilityConfigCount++;
    }
    // Markers
    if (doMarkers) {
        arucoConfig.capability = XR_SPATIAL_CAPABILITY_MARKER_TRACKING_ARUCO_MARKER_EXT;
        arucoConfig.enabledComponentCount = 2;
        arucoConfig.enabledComponents = markerComponents.data();
        arucoConfig.arUcoDict = XR_SPATIAL_MARKER_ARUCO_DICT_5X5_1000_EXT;

        XrSpatialMarkerStaticOptimizationEXT staticMarkers{XR_TYPE_SPATIAL_MARKER_STATIC_OPTIMIZATION_EXT, NULL};
        staticMarkers.optimizeForStaticMarker = 0;
        arucoConfig.next = reinterpret_cast<void*>(&staticMarkers);
        configs.push_back(reinterpret_cast<XrSpatialCapabilityConfigurationBaseHeaderEXT*>(&arucoConfig));
        info.capabilityConfigCount++;
    }
    info.capabilityConfigs = configs.data();

    XrFutureEXT future;
    XRCHECK(xrCreateSpatialContextAsyncEXT(m_session, &info, &future));
    XrFuturePollInfoEXT pollInfo{XR_TYPE_FUTURE_POLL_INFO_EXT, NULL};
    XrFuturePollResultEXT pollResult{XR_TYPE_FUTURE_POLL_RESULT_EXT, NULL};
    pollInfo.future = future;
    pollResult.state = XR_FUTURE_STATE_PENDING_EXT;

    // The max wait is "long enough". The operation should be ready almost immediately.
    const auto start = std::chrono::steady_clock::now();
    const auto timeoutMs = std::chrono::milliseconds(5000);
    while (pollResult.state == XR_FUTURE_STATE_PENDING_EXT) {
        XRCHECK(xrPollFutureEXT(m_instance, &pollInfo, &pollResult));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (durationMs > timeoutMs) {
            std::cerr << "Context creation async operation pending for too long. Aborting program.\n";
            abort();
        }
    }

    XrCreateSpatialContextCompletionEXT completion{XR_TYPE_CREATE_SPATIAL_CONTEXT_COMPLETION_EXT, NULL};
    XRCHECK(xrCreateSpatialContextCompleteEXT(m_session, future, &completion));
    if (completion.futureResult != XR_SUCCESS) {
        std::cerr << "Context creation async operation failed. Aborting program.\n";
        abort();
    }
    return completion.spatialContext;
}

void SpatialEntityHelper::doSpatialDiscovery(XrSpatialContextEXT context, XrTime timestamp)
{
    XrFutureEXT future;
    XrSpatialDiscoverySnapshotCreateInfoEXT createInfo{XR_TYPE_SPATIAL_DISCOVERY_SNAPSHOT_CREATE_INFO_EXT, NULL};
    std::vector<XrSpatialComponentTypeEXT> components{XR_SPATIAL_COMPONENT_TYPE_MARKER_EXT};

    createInfo.componentTypes = components.data();
    createInfo.componentTypeCount = static_cast<uint32_t>(components.size());

    XRCHECK(xrCreateSpatialDiscoverySnapshotAsyncEXT(context, &createInfo, &future));
    XrFuturePollInfoEXT pollInfo{XR_TYPE_FUTURE_POLL_INFO_EXT, NULL};
    XrFuturePollResultEXT pollResult{XR_TYPE_FUTURE_POLL_RESULT_EXT, NULL};
    pollInfo.future = future;
    pollResult.state = XR_FUTURE_STATE_PENDING_EXT;

    // This async operation should practically finish in less than a millisecond. Abort on long wait.
    const auto start = std::chrono::steady_clock::now();
    const auto timeoutMs = std::chrono::milliseconds(5000);
    while (pollResult.state == XR_FUTURE_STATE_PENDING_EXT) {
        XRCHECK(xrPollFutureEXT(m_instance, &pollInfo, &pollResult));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        auto durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (durationMs > timeoutMs) {
            std::cerr << "Discovery async operation pending for too long. Aborting program.\n";
            abort();
        }
    }

    XrCreateSpatialDiscoverySnapshotCompletionEXT completion{XR_TYPE_CREATE_SPATIAL_DISCOVERY_SNAPSHOT_COMPLETION_EXT, NULL};
    XrCreateSpatialDiscoverySnapshotCompletionInfoEXT completionInfo{XR_TYPE_CREATE_SPATIAL_DISCOVERY_SNAPSHOT_COMPLETION_INFO_EXT, NULL};
    completionInfo.future = future;
    completionInfo.baseSpace = m_baseSpace;
    completionInfo.time = timestamp;
    XRCHECK(xrCreateSpatialDiscoverySnapshotCompleteEXT(context, &completionInfo, &completion));

    if (completion.futureResult != XR_SUCCESS) {
        std::cerr << "Discovery async operation failed. Aborting program.\n";
        abort();
    }

    // Kill old marker handles, we create new ones according to discovered ids.
    for (auto entity : m_markers) {
        XRCHECK(xrDestroySpatialEntityEXT(entity));
    }
    m_markers.clear();

    XrSpatialComponentDataQueryConditionEXT entityQuery{XR_TYPE_SPATIAL_COMPONENT_DATA_QUERY_CONDITION_EXT, NULL};
    XrSpatialComponentDataQueryResultEXT queryResult{XR_TYPE_SPATIAL_COMPONENT_DATA_QUERY_RESULT_EXT, NULL};

    std::vector<XrSpatialComponentTypeEXT> markerComponents = {XR_SPATIAL_COMPONENT_TYPE_MARKER_EXT, XR_SPATIAL_COMPONENT_TYPE_BOUNDED_2D_EXT};
    entityQuery.componentTypes = markerComponents.data();
    entityQuery.componentTypeCount = static_cast<uint32_t>(markerComponents.size());
    queryResult.entityIdCapacityInput = 0;
    queryResult.entityStateCapacityInput = 0;

    // Query sizes
    XRCHECK(xrQuerySpatialComponentDataEXT(completion.snapshot, &entityQuery, &queryResult));

    std::vector<XrSpatialEntityIdEXT> entityIds(queryResult.entityIdCountOutput);
    std::vector<XrSpatialEntityTrackingStateEXT> entityStates(queryResult.entityStateCountOutput);

    queryResult.entityIds = entityIds.data();
    queryResult.entityStates = entityStates.data();
    queryResult.entityIdCapacityInput = static_cast<uint32_t>(entityIds.size());
    queryResult.entityStateCapacityInput = static_cast<uint32_t>(entityStates.size());

    // Query data
    XRCHECK(xrQuerySpatialComponentDataEXT(completion.snapshot, &entityQuery, &queryResult));

    XrSpatialEntityFromIdCreateInfoEXT entityCreateInfo{XR_TYPE_SPATIAL_ENTITY_FROM_ID_CREATE_INFO_EXT, NULL};
    for (auto id : entityIds) {
        XrSpatialEntityEXT entity;
        entityCreateInfo.entityId = id;
        XRCHECK(xrCreateSpatialEntityFromIdEXT(context, &entityCreateInfo, &entity));
        m_markers.push_back(entity);
    }

    // Snapshots must be destroyed manually when no longer needed
    XRCHECK(xrDestroySpatialSnapshotEXT(completion.snapshot));
}

void SpatialEntityHelper::getUpdatedPoses(
    XrSpatialContextEXT context, XrTime timestamp, std::vector<XrPosef>& outAnchorPoses, std::vector<XrPosef>& outMarkerPoses)
{
    size_t numEntities = m_anchors.size() + m_markers.size();
    std::vector<XrSpatialEntityEXT> entities;
    entities.insert(entities.end(), m_anchors.begin(), m_anchors.end());
    entities.insert(entities.end(), m_markers.begin(), m_markers.end());

    // we want the components that have the pose information
    std::vector<XrSpatialComponentTypeEXT> components;
    if (m_anchors.size() > 0) {
        components.push_back(XR_SPATIAL_COMPONENT_TYPE_ANCHOR_EXT);
    }
    if (m_markers.size() > 0) {
        components.push_back(XR_SPATIAL_COMPONENT_TYPE_BOUNDED_2D_EXT);
    }

    XrSpatialUpdateSnapshotCreateInfoEXT createInfo{XR_TYPE_SPATIAL_UPDATE_SNAPSHOT_CREATE_INFO_EXT, NULL};
    createInfo.baseSpace = m_baseSpace;
    createInfo.time = timestamp;
    createInfo.componentTypes = NULL;
    createInfo.componentTypeCount = 0;
    createInfo.entities = entities.data();
    createInfo.entityCount = static_cast<uint32_t>(entities.size());

    // Create a snapshot with given entities
    XrSpatialSnapshotEXT snapshot;
    XRCHECK(xrCreateSpatialUpdateSnapshotEXT(context, &createInfo, &snapshot));

    XrSpatialComponentDataQueryConditionEXT entityQuery{XR_TYPE_SPATIAL_COMPONENT_DATA_QUERY_CONDITION_EXT, NULL};
    XrSpatialComponentDataQueryResultEXT queryResult{XR_TYPE_SPATIAL_COMPONENT_DATA_QUERY_RESULT_EXT, NULL};

    entityQuery.componentTypeCount = 0;

    std::vector<XrSpatialEntityIdEXT> entityIds(numEntities);
    std::vector<XrSpatialEntityTrackingStateEXT> entityStates(numEntities);

    queryResult.entityIdCapacityInput = static_cast<uint32_t>(numEntities);
    queryResult.entityIds = entityIds.data();
    queryResult.entityStateCapacityInput = static_cast<uint32_t>(numEntities);
    queryResult.entityStates = entityStates.data();

    outAnchorPoses.clear();
    outMarkerPoses.clear();
    outAnchorPoses.reserve(m_anchors.size());
    outMarkerPoses.reserve(m_markers.size());
    std::vector<XrSpatialBounded2DDataEXT> boundData(m_markers.size());
    std::vector<XrPosef> anchorPoseData(m_anchors.size());

    // Data is written to component data list structs
    XrSpatialComponentAnchorListEXT anchorData{XR_TYPE_SPATIAL_COMPONENT_ANCHOR_LIST_EXT, NULL};
    XrSpatialComponentBounded2DListEXT markerData{XR_TYPE_SPATIAL_COMPONENT_BOUNDED_2D_LIST_EXT, NULL};
    anchorData.locationCount = static_cast<uint32_t>(m_anchors.size());
    anchorData.locations = anchorPoseData.data();
    markerData.boundCount = static_cast<uint32_t>(m_markers.size());
    markerData.bounds = boundData.data();
    std::vector<XrSpatialComponentTypeEXT> queryComponents;

    if (m_anchors.size() > 0) {
        queryResult.next = reinterpret_cast<void*>(&anchorData);
        queryComponents = {XR_SPATIAL_COMPONENT_TYPE_ANCHOR_EXT};
        entityQuery.componentTypeCount = 1;
        entityQuery.componentTypes = queryComponents.data();

        // query anchor data
        XRCHECK(xrQuerySpatialComponentDataEXT(snapshot, &entityQuery, &queryResult));
        for (uint32_t i = 0; i < queryResult.entityStateCountOutput; i++) {
            if (queryResult.entityStates[i] == XR_SPATIAL_ENTITY_TRACKING_STATE_TRACKING_EXT) {
                outAnchorPoses.push_back(anchorPoseData[i]);
            } else if (queryResult.entityStates[i] == XR_SPATIAL_ENTITY_TRACKING_STATE_STOPPED_EXT) {
                // This check is here just for testing alternative anchoring algorithms, not expeted to happen with production version
                std::printf("Anchor tracking state STOPPED. Anchor creation has failed.\n");
            }
        }
    }

    if (m_markers.size() > 0) {
        queryResult.next = reinterpret_cast<void*>(&markerData);
        queryComponents = {XR_SPATIAL_COMPONENT_TYPE_BOUNDED_2D_EXT};
        entityQuery.componentTypeCount = 1;
        entityQuery.componentTypes = queryComponents.data();
        // Query 2DBounded data and get the pose (center)
        XRCHECK(xrQuerySpatialComponentDataEXT(snapshot, &entityQuery, &queryResult));
        for (const auto& bound : boundData) {
            outMarkerPoses.push_back(bound.center);
        }
    }
    // Snapshots must be destroyed manually
    XRCHECK(xrDestroySpatialSnapshotEXT(snapshot));
}

void SpatialEntityHelper::createAnchor(XrSpatialContextEXT context, const XrSpace& space, const XrPosef& pose, const XrTime time)
{
    XrSpatialEntityIdEXT entityId;
    XrSpatialEntityEXT entity;
    XrSpatialAnchorCreateInfoEXT createInfo{XR_TYPE_SPATIAL_ANCHOR_CREATE_INFO_EXT, NULL};
    createInfo.pose = pose;
    createInfo.baseSpace = space;
    createInfo.time = time;
    XRCHECK(xrCreateSpatialAnchorEXT(context, &createInfo, &entityId, &entity));
    m_anchors.push_back(entity);
}

void SpatialEntityHelper::destroyAnchors(XrSpatialContextEXT context)
{
    for (auto entity : m_anchors) {
        XRCHECK(xrDestroySpatialEntityEXT(entity));
    }
    m_anchors.clear();
}


void SpatialEntityHelper::destroyContext(XrSpatialContextEXT context) const { XRCHECK(xrDestroySpatialContextEXT(context)); }