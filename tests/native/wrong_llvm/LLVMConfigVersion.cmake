# LLVM's own version file takes a later patch release as compatible with a request for an earlier
# one. This one does the same, so only an exact request rejects it.
set(PACKAGE_VERSION "23.1.8")
set(PACKAGE_VERSION_COMPATIBLE TRUE)
if(PACKAGE_FIND_VERSION VERSION_EQUAL PACKAGE_VERSION)
    set(PACKAGE_VERSION_EXACT TRUE)
endif()
