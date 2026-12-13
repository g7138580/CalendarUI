set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_PROVIDED_FORTRAN ON)

# No toolset pin.
#
# This used to pin VCPKG_PLATFORM_TOOLSET_VERSION to 14.44, because the old
# manifest baseline pulled fmt 9.1.0, which uses stdext::checked_array_iterator
# -- removed from the MSVC STL in 14.5x (VS 2026). The CommonLibSSE-NG update
# dropped fmt altogether (spdlog now formats through std::format), so the pin
# only got in the way: on a VS 2026 install vcpkg could no longer resolve the
# pinned 14.44 compiler ("No CMAKE_C_COMPILER could be found") and every
# dependency failed before building.
