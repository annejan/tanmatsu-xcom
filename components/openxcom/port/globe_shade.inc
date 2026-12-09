// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The body of CreateShadowWithoutCache::func() in OpenXcom's Globe.cpp, put
// there at configure time (components/openxcom/CMakeLists.txt). Upstream does
// the same sums in double: the ESP32-P4 has an FPU for float only, so each of
// the 20-odd double operations per pixel is a library call. In build 3 that
// made the globe take about 250 ms a frame (4 fps). The same sums in float,
// in the same order, as upstream's circle_norm() and CreateShadow.
{
    const float r     = (float)radius;
    const float x     = (float)offset.x;
    const float y     = (float)offset.y;
    const float limit = r * r;
    const float t     = x * x + y * y;
    // Outside the circle upstream's earth.z is 0: no pixel.
    if (dest && limit > t)
    {
        const float norm = 1.f / r;
        const float dx   = x * norm - (float)sun.x;
        const float dy   = y * norm - (float)sun.y;
        const float dz   = __builtin_sqrtf(limit - t) * norm - (float)sun.z;
        float       v    = (dx * dx + (dz * dz + dy * dy) - 2.f) * 125.f;
        if (v < -110.f)
            v = -31.f;
        else if (v > 120.f)
            v = 50.f;
        else
            v = static_data.shade_gradient[(Sint16)v + 120];
        v -= noise;
        const Uint8 shadow = (Uint8)(v < 0.f ? 0.f : v > 31.f ? 31.f : v);
        if (CreateShadow::isOcean(dest))
            dest = CreateShadow::getOceanShadow(shadow);
        else
            dest = CreateShadow::getLandShadow(dest, shadow);
    }
    else
    {
        dest = 0;
    }
}
