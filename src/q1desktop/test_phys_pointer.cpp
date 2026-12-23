// The pointer between the laser and a real mouse (phys_pointer.h).
#undef NDEBUG
#include "phys_pointer.h"
#include <cassert>
#include <cstdio>

int main()
{
	PhysPointer p;
	assert(p.laser_move() && p.laser_button(1, true) && p.laser_button(1, false)); // no mouse: all of the laser's goes through

	p.move(5, -3, 1280, 720, 100, 200); // from where the laser had left it
	assert(p.on && p.x == 105 && p.y == 197);
	assert(!p.laser_move()); // a controller lying on the table no longer moves it
	p.move(-1e4, 1e4, 1280, 720, 0, 0); // stays on the screen
	assert(p.x == 0 && p.y == 719);
	p.move(0.4, 0, 1280, 720, 0, 0); // slow moves add up
	p.move(0.4, 0, 1280, 720, 0, 0);
	p.move(0.4, 0, 1280, 720, 0, 0);
	assert(p.x > 1.1 && p.x < 1.3);

	assert(!p.laser_button(1, true) && !p.on);  // the laser's press takes the pointer back, and is no click
	assert(p.laser_move() && !p.laser_button(1, false));
	assert(p.laser_button(1, true) && p.laser_button(1, false)); // the next one is

	p.move(1, 1, 1280, 720, 10, 10);
	p.laser_enter();
	assert(p.laser_move());

	WheelNotches w;
	assert(w.add(120) == 1 && w.add(-240) == -2);
	assert(w.add(40) == 0 && w.add(40) == 0 && w.add(40.001) == 1);
	assert(w.add(60) == 0 && w.add(-60) == 0 && w.add(-60) == -1);
	puts("ok");
}
