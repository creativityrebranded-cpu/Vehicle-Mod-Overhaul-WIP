#pragma once
// Far-slot cell load (notes/FAR_CELL_LOAD_PLAN_20261220.md): the exterior grid cell of a position, computed as FUN_140595DF0 does:
// s = coordinate * 0.01f (DAT_144F03EEC, 100 m cells), truncated, minus one when the truncation rounded up (negative fractions).
namespace cellgrid {
inline int Of(float coordinate)
{
	const float s = coordinate * 0.01f;
	const int t = static_cast<int>(s);
	return (s - static_cast<float>(t) >= 0.0f) ? t : t - 1;
}
inline bool Valid(float x,float y) {
    const float a=x*.01f,b=y*.01f;
    return a>=-32768.f&&a<32768.f&&b>=-32768.f&&b<32768.f;
}
}
