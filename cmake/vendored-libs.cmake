
# third party warnings are somebody else's problem: silence the target's own
# compiles, and make its include dirs system so its headers are quiet in ours
function(turn_off_vendored_lib_warnings target)
    if (NOT TARGET ${target})
        message(FATAL_ERROR "turn_off_vendored_lib_warnings: no target '${target}'")
    endif ()

    get_target_property(type ${target} TYPE)
    if (NOT type STREQUAL "INTERFACE_LIBRARY")
        if (MSVC)
            target_compile_options(${target} PRIVATE /W0)
        else ()
            target_compile_options(${target} PRIVATE -w)
        endif ()
    endif ()

    get_target_property(incs ${target} INTERFACE_INCLUDE_DIRECTORIES)
    if (incs)
        set_property(TARGET ${target} APPEND PROPERTY INTERFACE_SYSTEM_INCLUDE_DIRECTORIES ${incs})
    endif ()
endfunction()
