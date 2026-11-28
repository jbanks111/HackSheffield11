# SDL3 Starter

A small shape based starting point for a game. Both players and enemies use their four directional animations in the repository's `player_tiles` folder; numbered frames loop during movement. The blue player square, green player-two square, and red enemy circles are hidden behind their sprites. Yellow squares are shots.

## Controls

- Touch: use the lower-left joystick to move and the lower-right joystick to aim and fire. Tap the center of the right joystick to fire at the nearest enemy.
- Mouse: click and drag either joystick. Drag the right joystick to aim and fire; click its center to auto-aim at the nearest enemy.
- Keyboard: WASD or arrow keys to move, Space to shoot, Escape to quit.
- Gamepad: left stick to move, South face button (A on Xbox, Cross on PlayStation) to shoot.

The right aiming joystick controls shot direction independently of player movement. Shooting while aiming repeats automatically; a center tap fires at the nearest enemy. Player one carries a rifle that fires one bullet per shot. Player two carries a shotgun that fires five pellets in a fan per shot; a volley uses one ammo round. Each player has 10 shots; after the magazine empties, firing pauses for 2 seconds, then ammo regenerates one round every 0.25 seconds. Ammo is shown below the health hearts. When movement stops, the player keeps facing the last direction moved. Enemies appear around the edges, wander, and disappear when hit by a shot.

## Build

Configure and build the top-level sample repository with CMake. The `my_sdl_game` target is included in the generated Visual Studio solution and can be selected as the startup project.

Code lives in `src/main.cpp`. The starter uses simple shapes and links SDL3 directly; the parent sample's SDL source folders supply the library.
