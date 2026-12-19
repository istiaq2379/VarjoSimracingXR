# Unit tests

GoogleTest through CTest. No headset, GPU or OpenXR runtime: OpenXR calls go to fakes. Needs CMake 3.20 or later and a C++17 compiler (MSVC, clang or gcc). The first configure fetches GoogleTest v1.15.2.

From the repository root:

```
cmake -S tests/unit -B build/unit
cmake --build build/unit --config Debug
ctest --test-dir build/unit -C Debug --output-on-failure
```

Test names carry their ID, for example `BenchHost.UT23_ViewSpaceCreatedWithFoveationOff`; run one ID with `ctest --test-dir build/unit -C Debug -R UT23`. Results go in `tests/results/unit.csv`.
