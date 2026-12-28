# own_code(<target>...): our own code, not third-party. Calling a function that no header declares is an
# error in every compiler: Zig refuses it, while MSVC and gcc only warn, so a build here could pass and the
# setups' fail.
function(own_code)
    foreach(t IN LISTS ARGN)
        if(MSVC)
            target_compile_options(${t} PRIVATE /we4013)
        else()
            target_compile_options(${t} PRIVATE $<$<COMPILE_LANGUAGE:C>:-Werror=implicit-function-declaration>)
        endif()
    endforeach()
endfunction()
