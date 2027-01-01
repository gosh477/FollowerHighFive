set_xmakever("3.0.0")

set_project("FollowerHighFive")
set_version("0.5.0")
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
    add_files("src/plugin.cpp", "src/ClapSound.cpp", "src/Menu.cpp")
    add_syslinks("winmm")
    add_headerfiles("src/*.h")
    add_defines("NOMINMAX")
    -- The plugin writes its own ini. An older copy left in dist would overwrite the player's settings.
    after_build(function()
        os.tryrm(path.join(os.projectdir(), "dist", "SKSE", "Plugins", "FollowerHighFive.ini"))
    end)
target_end()
