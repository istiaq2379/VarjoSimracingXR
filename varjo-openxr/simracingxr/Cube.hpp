#pragma once

const int cubeVertexCount = 8;
const int cubeVertexStride = 6 * sizeof(float);

inline float cubeVertices[8][6]{
    {-0.1f, -0.1f, -0.1f, 0, 0, 0},
    {-0.1f, -0.1f, 0.1f, 0, 0, 1},
    {-0.1f, 0.1f, -0.1f, 0, 1, 0},
    {-0.1f, 0.1f, 0.1f, 0, 1, 1},
    {0.1f, -0.1f, -0.1f, 1, 0, 0},
    {0.1f, -0.1f, 0.1f, 1, 0, 1},
    {0.1f, 0.1f, -0.1f, 1, 1, 0},
    {0.1f, 0.1f, 0.1f, 1, 1, 1},
};

const int cubeIndicesCount = 36;
inline unsigned short cubeIndices[12][3]{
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