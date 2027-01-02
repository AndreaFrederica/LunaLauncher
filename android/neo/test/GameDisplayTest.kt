// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import org.junit.Assert.*
import org.junit.Test

class GameDisplayTest {
    @Test fun defaultAndNative() {
        val expected = GameDisplay(2400,1080,3200,1440,0,0)
        for (spec in listOf("", "inherit", "0,99999,0,50,50,50", "75,1280,720,100,50,50"))
            assertEquals(expected,GameDisplay.calculate(3200,1440,spec))
        assertEquals(GameDisplay(3200,1440,3200,1440,0,0),GameDisplay.calculate(3200,1440,"100,1280,720,100,50,50"))
    }
    @Test fun fixedSizeAndBlackBars() {
        val d = GameDisplay.calculate(3200,1440,"0,1280,720,75,25,100")
        assertEquals(GameDisplay(1280,720,1920,1080,320,360),d)
        assertFalse(d.contains(319f,360f))
        assertFalse(d.contains(2240f,1440f))
        assertTrue(d.contains(320f,360f))
        assertEquals(640f,d.x(1280f),0.001f)
        assertEquals(360f,d.y(900f),0.001f)
        assertEquals(120f,d.deltaX(180f),0.001f)
        assertEquals(1337f,d.screenX(d.x(1337f)),0.001f)
        assertEquals(470f,d.screenY(d.y(470f)),0.001f)
    }
    @Test fun renderScaleIsIndependentOfWindowSize() {
        val d=GameDisplay.calculate(3200,1440,"50,1280,720,80,50,50")
        assertEquals(GameDisplay(1600,720,2560,1152,320,144),d)
    }
}
