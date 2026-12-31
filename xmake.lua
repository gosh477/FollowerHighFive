set_xmakever("3.0.0")

set_project("FollowerHighFive")
set_version("0.1.0")
set_license("GPL-3.0")
set_languages("c++23")
set_arch("x64")
set_defaultmode("releasedbg")
add_rules("mode.debug", "mode.releasedbg")

includes("lib/commonlibsse-ng")

target("FollowerHighFive")
    add_rules("commonlibsse-ng.plugin", {
        name = "FollowerHighFive",
        author = "FollowerHighFive",
        description = "Post-fight high fives with followers"
    })
    add_files("src/plugin.cpp")
    add_headerfiles("src/*.h")
    add_includedirs("src")
    add_defines("NOMINMAX")
target_end()
