# webview (MIT) and the WebView2 SDK header, for "open website" in the game window
# (host/web_overlay.cpp). Both come from the offline kit, or are downloaded into it,
# SHA-256 checked (cmake/Deps.cmake pins the versions and hashes).

include(${CMAKE_CURRENT_LIST_DIR}/Deps.cmake)          # PSP2I_WEBVIEW_VERSION, PSP2I_WEBVIEW2_VERSION

function(psp2i_fetch_webview inc_out)
    set(${inc_out} "" PARENT_SCOPE)
    set(dir "${CMAKE_BINARY_DIR}/_deps/webview")
    set(inc "${dir}/include")

    if(NOT EXISTS "${inc}/webview/webview.h")
        # (older builds kept the download as _deps/webview/webview.tar.gz: taken into the kit if right)
        psp2i_dep("webview-${PSP2I_WEBVIEW_VERSION}.tar.gz" tgz SEED "${dir}/webview.tar.gz")
        if(NOT tgz)
            message(WARNING "webview: no webview-${PSP2I_WEBVIEW_VERSION}.tar.gz; \"open website\" will use the default browser")
            return()
        endif()
        file(ARCHIVE_EXTRACT INPUT "${tgz}" DESTINATION "${dir}/src"
             PATTERNS "webview-${PSP2I_WEBVIEW_VERSION}/core/include/webview/webview.h"
                      "webview-${PSP2I_WEBVIEW_VERSION}/LICENSE" TOUCH)
        file(COPY "${dir}/src/webview-${PSP2I_WEBVIEW_VERSION}/core/include/webview/webview.h" DESTINATION "${inc}/webview")
        file(COPY "${dir}/src/webview-${PSP2I_WEBVIEW_VERSION}/LICENSE" DESTINATION "${dir}")
    endif()

    if(WIN32 AND NOT EXISTS "${inc}/WebView2.h")
        psp2i_dep("Microsoft.Web.WebView2.${PSP2I_WEBVIEW2_VERSION}.nupkg" nupkg SEED "${dir}/webview2.zip")
        if(NOT nupkg)
            message(WARNING "webview: no WebView2 SDK; \"open website\" will use the default browser")
            return()
        endif()
        file(ARCHIVE_EXTRACT INPUT "${nupkg}" DESTINATION "${dir}/webview2"
             PATTERNS "build/native/include/WebView2.h" "LICENSE.txt" TOUCH)
        file(COPY "${dir}/webview2/build/native/include/WebView2.h" DESTINATION "${inc}")
        file(COPY "${dir}/webview2/LICENSE.txt" DESTINATION "${dir}")
        file(RENAME "${dir}/LICENSE.txt" "${dir}/WebView2-LICENSE.txt")
    endif()
    set(${inc_out} "${inc}" PARENT_SCOPE)
endfunction()
