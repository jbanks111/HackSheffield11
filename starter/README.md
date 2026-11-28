# SDL3 Starter

A small shape based starting point for a game. The player uses the four directional animations in the repository's `player_tiles` folder; the numbered frames loop while moving and frame 1 is used while idle. Yellow squares are shots, orange circles are enemies, and the red circle is the shoot button.

## Controls

- Touch: use one finger on the lower left joystick and another on the lower right shoot button. Hold shoot to fire repeatedly while moving.
- Mouse: click and drag the lower left joystick; hold Space to shoot while steering, or click and hold the shoot button when stationary.
- Keyboard: WASD or arrow keys to move, Space to shoot, Escape to quit.
- Gamepad: left stick to move, South face button (A on Xbox, Cross on PlayStation) to shoot.

Shots travel in the direction the player is moving. When movement stops, the player keeps facing the last direction moved. Enemies appear around the edges, wander, and disappear when hit by a shot.

## Build

Configure and build the top-level sample repository with CMake. The `my_sdl_game` target is included in the generated Visual Studio solution and can be selected as the startup project.

Code lives in `src/main.cpp`. The starter uses simple shapes and links SDL3 directly; the parent sample's SDL source folders supply the library.
