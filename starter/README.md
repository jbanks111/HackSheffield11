# SDL3 Starter

A small shape based starting point for a game. Both players and enemies use their four directional animations in the repository's `player_tiles` folder; numbered frames loop during movement. The blue player square, green player-two square, and red enemy circles are hidden behind their sprites. Yellow squares are shots.

## Controls

- Touch: use the lower-left joystick to move and the lower-right joystick to aim and fire. Tap the center of the right joystick to fire at the nearest enemy.
- Mouse: click and drag either joystick. Drag the right joystick to aim and fire; click its center to auto-aim at the nearest enemy.
- Keyboard: WASD or arrow keys to move, Space to shoot, E to use a held power-up, Escape to quit.
- Gamepad: left stick to move, South face button (A on Xbox, Cross on PlayStation) to shoot.

The right aiming joystick controls shot direction independently of player movement. Shooting while aiming repeats automatically; a center tap fires at the nearest enemy. The rifle skin has 10 rounds and deals one damage per bullet. The pistol skin has 5 rounds and deals double damage per bullet. Weapon type and ammo capacity follow the selected skin, including when the host swaps the players' skins on the title screen. After any shot, ammo regeneration waits until the player has not fired for 2 seconds, then restores one round every 0.25 seconds, including when the magazine is only partly used. Enemies have a 15% chance to drop a full-health potion, a 5% chance to drop a five-second unlimited shotgun, and a 5% chance to drop a three-second Uzi spray. Walk over drops to collect them. Only one weapon power-up can be held at a time; once activated, another can be collected, but its button waits until the current effect ends. Use the on-screen button or press E to activate a held power-up. Ammo is shown below the health hearts. When movement stops, the player keeps facing the last direction moved. Enemies appear around the edges and wander until defeated.

## Build

Configure and build the top-level sample repository with CMake. The `my_sdl_game` target is included in the generated Visual Studio solution and can be selected as the startup project.

Code lives in `src/main.cpp`. The starter uses simple shapes and links SDL3 directly; the parent sample's SDL source folders supply the library.
