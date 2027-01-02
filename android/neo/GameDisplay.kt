// SPDX-License-Identifier: MPL-2.0
package org.lunalauncher.neo

import kotlin.math.roundToInt

/** All positions are in the enclosing game's content area, independent of UI density. */
internal data class GameDisplay(val width: Int, val height: Int, val viewWidth: Int, val viewHeight: Int,
                                val left: Int, val top: Int) {
    fun contains(x: Float, y: Float) = x >= left && y >= top && x < left + viewWidth && y < top + viewHeight
    fun x(px: Float) = deltaX(px-left).coerceIn(0f,width-1f)
    fun y(py: Float) = deltaY(py-top).coerceIn(0f,height-1f)
    fun deltaX(px: Float) = px * width / viewWidth
    fun deltaY(py: Float) = py * height / viewHeight
    fun screenX(x: Float) = left + x * viewWidth / width
    fun screenY(y: Float) = top + y * viewHeight / height

    companion object {
        // A single preference is inherited atomically. Zero percent selects fixed dimensions.
        // percent, fixed width, fixed height, display zoom, horizontal and vertical alignment.
        fun calculate(w: Int, h: Int, spec: String): GameDisplay {
            require(w > 0 && h > 0)
            val values = spec.split(',').map { it.toIntOrNull() ?: -1 }
            val valid = values.size == 6 && (values[0] in 30..100 || values[0] == 0) &&
                values[1] in 480..4096 && values[2] in 270..2160 && values[1] >= values[2] &&
                values[3] in 40..100 && values[4] in 0..100 && values[5] in 0..100
            val p = if (valid) values else listOf(75,1280,720,100,50,50)
            val ratio = maxOf(p[0]/100.0, minOf(1.0, maxOf(480.0/w,270.0/h)))
            fun scaled(side: Int) = if (ratio == 1.0) side else ((side*ratio/2).roundToInt()*2).coerceAtLeast(2)
            val rw = if (p[0] == 0) p[1] else scaled(w)
            val rh = if (p[0] == 0) p[2] else scaled(h)
            val fit = minOf(w.toDouble()/rw,h.toDouble()/rh) * p[3]/100
            val dw = (rw*fit).roundToInt().coerceIn(1,w)
            val dh = (rh*fit).roundToInt().coerceIn(1,h)
            return GameDisplay(rw,rh,dw,dh,((w-dw)*p[4]/100.0).roundToInt(),((h-dh)*p[5]/100.0).roundToInt())
        }
    }
}
