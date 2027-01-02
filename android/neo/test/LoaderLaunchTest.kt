// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import org.junit.Assert.*
import org.junit.Test

class LoaderLaunchTest {
    private val bridge = listOf("/android/lwjgl.jar","/android/lwjgl-sdl.jar","/android/lwjgl-lwjglx.jar")
    private val sdl = "/libraries/org/lwjgl/lwjgl-sdl/3.4.3/lwjgl-sdl-3.4.3.jar"
    private val foundation = "top.outlands.foundation.boot.Foundation"

    @Test fun foundationDistributions() {
        for (loader in listOf("/libraries/com/cleanroommc/lwjgly/2.8.0/lwjgly-2.8.0.jar",
                              "/libraries/top/outlands/outlands/0.14.1/outlands-0.14.1.jar")) {
            val cp = listOf(sdl,loader,"/game/client.jar")
            val game = listOf("--tweakClass","net.minecraftforge.fml.common.launcher.FMLTweaker","--demo")
            val args = listOf("-XX:+UseCompactObjectHeaders","-Dfile.encoding=UTF-8")
            val result = LoaderLaunch.prepare(bridge,cp,args,foundation,game,854,480)
            assertEquals("3.4.1",LoaderLaunch.lwjglVersion(cp))
            assertTrue(result.jvm.containsAll(args))
            assertEquals(listOf("-cp","/android/lwjgl.jar:/android/lwjgl-sdl.jar:$loader:/game/client.jar",foundation) +
                game + listOf("--width","854","--height","480"),result.entry)
        }
    }

    @Test fun onlyLegacyClientsNeedLwjglx() {
        fun prepare(libs: List<String>) = LoaderLaunch.prepare(bridge,libs,emptyList(),
            "net.minecraft.client.main.Main",emptyList(),1920,1080)
        val legacy = "/libraries/org/lwjgl/lwjgl/lwjgl/2.9.4/lwjgl-2.9.4.jar"
        assertTrue(prepare(listOf(legacy)).entry[1].contains("lwjgl-lwjglx.jar"))
        assertFalse(prepare(listOf(sdl)).entry[1].contains("lwjgl-lwjglx.jar"))
        val gl = "/libraries/org/lwjgl/lwjgl-opengl/3.4.3/lwjgl-opengl-3.4.3.jar"
        val clean = prepare(listOf(legacy,sdl,gl,"/libraries/lwjgly-2.8.jar"))
        assertTrue(clean.entry[1].startsWith("$gl:"))
        assertFalse(clean.entry[1].contains("lwjgl-lwjglx.jar"))
        assertTrue("-XX:ActiveProcessorCount=3" in clean.jvm)
    }

    @Test fun graphicsOptionsAreScoped() {
        val args = listOf("--graphicsBackend=OPENGL", "--demo", "--graphicsBackend", "OPENGL")
        assertEquals(args, LoaderLaunch.graphicsArguments(args, "auto", true))
        assertEquals(args, LoaderLaunch.graphicsArguments(args, "vulkan", false))
        assertEquals(listOf("--demo", "--graphicsBackend", "VULKAN"), LoaderLaunch.graphicsArguments(args, "vulkan", true))
    }

    @Test fun otherLoadersKeepArguments() {
        val cp = listOf("/libraries/a b.jar","/game/client.jar")
        val args = listOf("--add-opens","java.base/java.lang=ALL-UNNAMED","-javaagent:/a b/agent.jar",
            "-DlegacyClassPath="+cp.joinToString(":"),"-Xmx1G","-XX:+UseG1GC")
        for (main in listOf("net.fabricmc.loader.impl.launch.knot.KnotClient",
            "org.quiltmc.loader.impl.launch.knot.KnotClient","net.minecraft.launchwrapper.Launch",
            "cpw.mods.bootstraplauncher.BootstrapLauncher","net.minecraft.client.main.Main")) {
            val result = LoaderLaunch.prepare(bridge,cp,args,main,listOf("--width","1024","--height=700","--width=640"),854,480)
            assertEquals("3.3.3",LoaderLaunch.lwjglVersion(cp))
            assertEquals(main,result.entry[2])
            assertEquals(listOf("--width","854","--height","480"),result.entry.takeLast(4))
            assertEquals(1,result.entry.count { it=="--width" })
            assertTrue(result.jvm.containsAll(args.take(3)))
            assertTrue("-DlegacyClassPath="+result.entry[1] in result.jvm)
            assertFalse("-XX:+UseSerialGC" in result.jvm)
            assertEquals(listOf("-Xmx1G"),result.jvm.filter { it.startsWith("-Xmx") })
        }
    }
}
