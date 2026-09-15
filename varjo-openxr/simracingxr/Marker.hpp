#pragma once

const int markerVertexCount = 8;
const int markerVertexStride = 6 * sizeof(float);

inline float markerVertices[8][6]{
    {-1.0f, -1.0f, -1.0f, 0, 0, 0},
    {-1.0f, -1.0f, 1.0f, 0, 0, 1},
    {-1.0f, 1.0f, -1.0f, 0, 1, 0},
    {-1.0f, 1.0f, 1.0f, 0, 1, 1},
    {1.0f, -1.0f, -1.0f, 1, 0, 0},
    {1.0f, -1.0f, 1.0f, 1, 0, 1},
    {1.0f, 1.0f, -1.0f, 1, 1, 0},
    {1.0f, 1.0f, 1.0f, 1, 1, 1},
};

const int markerIndicesCount = 36;
inline unsigned short markerIndices[12][3]{
    {0, 2, 1},
    {1, 2, 3},
    {4, 5, 6},
    {5, 7, 6},
    {0, 1, 5},
    {0, 5, 4},
    {2, 6, 7},
    {2, 7, 3},
    {0, 4, 6},
    {0, 6, 2},
    {1, 3, 7},
    {1, 7, 5},
};
