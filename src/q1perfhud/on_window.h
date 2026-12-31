// on_window.h: the performance overlay's place on an application's window (test_on_window.cpp)
#pragma once

//! Where the top left corner of a picture of w pixels goes on a window W wide: `x0, y0` is where it began in mangoapp's own window, which lies over a game's
//! whole one on the Frame. The bar of level 2 goes in the middle.
inline void OnWindow(int level, int w, int W, int x0, int y0, int &x, int &y)
{
	x = level == 2 ? (W > w ? (W - w) / 2 : 0) : x0;
	y = level == 2 ? 0 : y0;
}
