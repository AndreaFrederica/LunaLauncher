// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

/** Keep loader arguments as individual tokens, including module paths and Java agents. */
internal data class LoaderLaunch(val jvm: List<String>, val entry: List<String>) {
    companion object {
        private val gc = Regex("-XX:\\+Use\\w+GC")
        private val desktopLwjgl = Regex("/org/lwjgl/(lwjgl(?:-[a-z0-9]+)?)/[^/]+/[^/]+\\.jar$")
        private val merged = setOf("lwjgl", "lwjgl-glfw", "lwjgl-opengl", "lwjgl-opengles", "lwjgl-jemalloc", "lwjgl-egl")

        private val modern = Regex("""/org/lwjgl/lwjgl[^/]*/3\.(?:[4-9]|[1-9][0-9]+)\.""")
        fun lwjglVersion(libraries: List<String>) =
            if (libraries.any { modern.containsMatchIn(it) || it.contains("/org/lwjgl/lwjgl-sdl/") }) "3.4.1" else "3.3.3"

        fun graphicsArguments(args: List<String>, backend: String, supported: Boolean): List<String> {
            if (!supported || backend !in listOf("vulkan", "opengl")) return args
            val result = mutableListOf<String>()
            var i = 0
            while (i < args.size) {
                val arg = args[i++]
                if (arg == "--graphicsBackend") {
                    if (args.getOrNull(i)?.startsWith("-") == false) i++
                } else if (!arg.startsWith("--graphicsBackend=")) result.add(arg)
            }
            return result + listOf("--graphicsBackend", backend.uppercase())
        }

        fun prepare(bridge: List<String>, libraries: List<String>, options: List<String>,
                    main: String, game: List<String>, width: Int, height: Int): LoaderLaunch {
            require(main.isNotBlank() && main.first() !in "-@" && main.none { it.isWhitespace() || it == '\u0000' })
            require(bridge.isNotEmpty()) { "Missing Android LWJGL bridge" }
            // Both Foundation-based distributions provide their own LWJGL 2 compatibility classes.
            val ownInput = libraries.any {
                val name = it.substringAfterLast('/')
                name.startsWith("lwjgly-") || name.startsWith("outlands-") && it.contains("/top/outlands/outlands/")
            }
            val replacements = merged + bridge.map { it.substringAfterLast('/').removeSuffix(".jar") }
            val needsLwjgl2 = !ownInput && libraries.any { it.contains("/org/lwjgl/lwjgl/lwjgl/") }
            // Cleanroom's ContextCapabilities reads fields only present in the
            // matching desktop GL binding. Keep the Android SDL and core bridge.
            val glBinding = if (ownInput) libraries.filter { it.contains("/org/lwjgl/lwjgl-opengl/") &&
                !it.contains("natives-") && it.endsWith(".jar") } else emptyList()
            val cp = (glBinding + bridge.filterNot { !needsLwjgl2 && it.endsWith("/lwjgl-lwjglx.jar") } +
                libraries.filterNot { desktopLwjgl.find(it)?.groupValues?.get(1) in replacements }).distinct()
            val classpath = cp.joinToString(":")
            val original = libraries.joinToString(":")
            val jvm = mutableListOf<String>()
            if (options.none { it.startsWith("-Xms") }) jvm.add("-Xms128m")
            if (options.none { it.startsWith("-Xmx") }) jvm.add("-Xmx640m")
            if (options.none { gc.matches(it) }) jvm.add("-XX:+UseSerialGC")
            // Outlands 0.14.1 skips model progress updates when its worker
            // pool has only one thread. Allow two workers plus the game thread.
            val processors = if (ownInput) 3 else 2
            jvm.addAll(listOf("-XX:TieredStopAtLevel=1","-XX:ActiveProcessorCount=$processors"))
            var i = 0
            while (i < options.size) {
                val token = options[i++]
                when {
                    token in listOf("-cp","-classpath","--class-path") -> {
                        require(i < options.size) { "Missing class path argument" }
                        i++ // The final -cp contains the Android bridge.
                    }
                    token.startsWith("--class-path=") || token == "-XstartOnFirstThread" -> continue
                    token in listOf("-jar","-m","--module") || token.startsWith("--module=") ->
                        error("Loader must declare a Java main class")
                    else -> jvm.add(if (original.isEmpty()) token else token.replace(original,classpath))
                }
            }
            val entry = mutableListOf("-cp",classpath,main)
            // Replace desktop defaults, including --width=N, with the actual Surface size.
            var index = 0
            while (index < game.size) {
                val arg = game[index++]
                if (arg.substringBefore('=') in listOf("--width", "--height")) {
                    if ('=' !in arg && game.getOrNull(index)?.toIntOrNull() != null) index++
                } else entry.add(arg)
            }
            entry.addAll(listOf("--width", width.toString(), "--height", height.toString()))
            return LoaderLaunch(jvm,entry)
        }
    }
}
