#define SDL_MAIN_USE_CALLBACKS
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_mixer/SDL_mixer.h>

#include <string>
#include <SDL3_image/SDL_image.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <vector>

#include "usb_link.h"

namespace {
constexpr int screenWidth = 960;
constexpr int screenHeight = 640;
constexpr float playerSize = 28.0f;
constexpr float playerSpeed = 260.0f;
constexpr float bulletSpeed = 460.0f;
constexpr int shotgunPelletCount = 5;
constexpr float shotgunSpreadRadians = 0.62f;
constexpr float stickRadius = 62.0f;
constexpr float stickDeadZone = 8.0f;
constexpr float aimTapRadius = 36.0f;
constexpr float enemyRadius = 16.0f;
constexpr float fireInterval = 0.22f;
constexpr float playerAnimationFrameTime = 0.12f;
constexpr float playerDrawWidth = 46.0f;
constexpr float playerDrawHeight = 68.0f;
constexpr int enemiesPerWave = 3;
constexpr int totalEnemiesLevel1 = 12;   // 4 waves of 3
constexpr float timeBetweenWaves = 2.0f; // pause after a wave is cleared
constexpr float shotgunPowerUpDuration = 5.0f;
constexpr float uziPowerUpDuration = 3.0f;
constexpr float shotgunKickbackTime = 0.65f; // shotgun power-up: wait this long between blasts
constexpr float shotgunRecoil = 12.0f;       // ...and each blast knocks you back this far (0 = no knockback)
constexpr float uziBurstInterval = 0.10f;
constexpr float uziRotationSpeed = 12.0f;
constexpr int uziBulletsPerBurst = 3;
constexpr float uziFanRadians = 0.32f;

enum class Facing : size_t {
    Down,
    Left,
    Right,
    Up,
};

struct Vector2 {
    float x = 0.0f;
    float y = 0.0f;
};

Vector2 Normalized(Vector2 value) {
    const float length = std::sqrt(value.x * value.x + value.y * value.y);
    if (length <= 0.0001f) {
        return {};
    }
    return {value.x / length, value.y / length};
}

float Length(Vector2 value) {
    return std::sqrt(value.x * value.x + value.y * value.y);
}

float Distance(Vector2 a, Vector2 b);

// ---- Combat tuning (change these freely) ----
constexpr int playerMaxHp = 5;
constexpr int enemyMaxHp = 3;
constexpr int finalWaveEnemyHp = 5; // the last wave of the final stage is tougher
constexpr int playerAmmoCapacity = 10;
constexpr int player2PistolAmmoCapacity = 5;
constexpr int player2PistolDamage = 2;
constexpr float ammoReloadDelay = 2.0f;
constexpr float ammoRegenInterval = 0.25f;
constexpr float playerHitRadius = 14.0f;
constexpr float playerInvulnerableTime = 1.0f; // after being hit
constexpr float playerRespawnTime = 15.0f;     // when knocked out
constexpr float enemyBulletSpeed = 240.0f;
constexpr float enemyShootRange = 520.0f;
constexpr float enemyShootMinDelay = 1.6f;
constexpr float enemyShootMaxDelay = 3.2f;
constexpr float hitFlashTime = 0.12f;

// Who fired a bullet.
constexpr uint8_t ownerHostPlayer = 0;  // the player on the USB host phone (or single player)
constexpr uint8_t ownerGuestPlayer = 1; // the player on the other phone
constexpr uint8_t ownerEnemy = 2;

struct Bullet {
    Vector2 position;
    Vector2 direction;
    uint8_t owner = ownerHostPlayer;
    float speed = bulletSpeed;
    int damage = 1;
};

struct Enemy {
    Vector2 position;
    Vector2 direction;
    float speed = 70.0f;
    float timeToTurn = 0.0f;
    int hp = enemyMaxHp;
    int maxHp = enemyMaxHp;         // finalWaveEnemyHp for the last wave of stage 3
    float sidestep = 0.0f;          // stage 3 march: seconds left stepping round a tree/rock
    Vector2 sidestepDirection{};
    float wobblePhase = 0.0f;       // stage 3 march: each enemy sways a little differently
    float shootTimer = 2.0f;
    float hitFlash = 0.0f;
    Facing facing = Facing::Down;   // for the enemy sprite
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
};


enum class PowerUpType : uint8_t { none, health, shotgun, uzi };

struct Pickup {
    Vector2 position;
    PowerUpType type = PowerUpType::health;
};

float PowerUpDuration(PowerUpType type) {
    return type == PowerUpType::shotgun ? shotgunPowerUpDuration
         : type == PowerUpType::uzi ? uziPowerUpDuration : 0.0f;
}

// Hit points, invulnerability and respawn for one player. Index 0 = host player, 1 = guest player.

// One finished run on the scoreboard. Ranked: completed runs by fastest time, then DNF runs by total kills.
struct ScoreEntry {
    std::string p1Name = "---";
    std::string p2Name = "---";  // "---" when played solo
    bool completed = false;      // false = DNF (both players went down)
    float seconds = 0.0f;        // run time, start to victory
    int p1Kills = 0;
    int p2Kills = 0;
    bool latest = false;         // the run that just ended (highlighted; not saved)
    int TotalKills() const { return p1Kills + p2Kills; }
};

// ---- Player names: 3 characters, picked on the title screen
constexpr int nameLength = 3;
constexpr const char* nameAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
constexpr const char* maleDefaultName = "RAY";   // "player" sprites (usually P1)
constexpr const char* femaleDefaultName = "VIK"; // "player2" sprites (usually P2)

constexpr size_t maxLeaderboardEntries = 10;

// Hit points, invulnerability, kills and respawn for one player. Index 0 = host player, 1 = guest player.

struct PlayerStatus {
    int hp = playerMaxHp;
    int kills = 0;
    float invulnerable = 0.0f;
    float respawn = 0.0f;
    int ammo = playerAmmoCapacity;
    bool ammoReloading = false;
    float ammoReloadDelayLeft = 0.0f;
    float ammoRegenTimer = 0.0f;
    PowerUpType heldPowerUp = PowerUpType::none;
    PowerUpType activePowerUp = PowerUpType::none;
    float activePowerUpTimer = 0.0f;
    float uziFireTimer = 0.0f;
    float uziAngle = 0.0f;
    bool IsAlive() const { return hp > 0; }
};

// ---- Scene objects: trees and rocks that block movement and take damage ----
enum class ObstacleType : uint8_t { Cedar, Fir, Larch, RockLarge, RockSmall, Count };

struct ObstacleInfo {
    const char* file;   // image inside the scene folder
    float radius;       // collision circle
    int maxHp;
    bool isRock;        // rocks leave rubble, trees leave a stump
};

constexpr std::array<ObstacleInfo, static_cast<size_t>(ObstacleType::Count)> obstacleInfo{{
    {"tree_cedar.png", 30.0f, 10, false},
    {"tree_fir.png", 28.0f, 10, false},
    {"tree_larch.png", 26.0f, 8, false},
    {"rock_large.png", 31.0f, 20, true},
    {"rock_small.png", 18.0f, 10, true},
}};

const ObstacleInfo& InfoFor(ObstacleType type) {
    return obstacleInfo[static_cast<size_t>(type)];
}

struct Obstacle {
    Vector2 position;
    ObstacleType type = ObstacleType::Fir;
    int hp = 1;
    float hitFlash = 0.0f;
    bool IsStanding() const { return hp > 0; } // destroyed ones stay as a stump/rubble you can walk over
};

// Art for one scene (map). Every scene lives in its own folder under scenes/.
struct SceneArt {
    SDL_Texture* background = nullptr;
    std::array<SDL_Texture*, static_cast<size_t>(ObstacleType::Count)> obstacles{};
    SDL_Texture* stump = nullptr;
    SDL_Texture* rubble = nullptr;
    SDL_Texture* cabinFloor = nullptr; // scenes/cabin/ (stage 3)
    SDL_Texture* cabinWall = nullptr;
};

// ---- Cabin walls (stage 3). Walls block walking and bullets; windows block walking but let bullets through.
struct Wall {
    SDL_FRect rect;
    bool window = false;
};

// ---- Game flow: title screen -> stage 1 -> run -> stage 2 -> run -> stage 3 -> victory
enum class GamePhase : uint8_t { Title, Playing, Transition, Victory, GameOver };

// Screens with buttons instead of gameplay.
bool IsMenuPhase(GamePhase phase) {
    return phase == GamePhase::Title || phase == GamePhase::Victory || phase == GamePhase::GameOver;
}

constexpr float waveDelay = 1.5f;         // breather between waves
constexpr float marchSpeedMin = 26.0f;    // stage 3: slow walk across the yard (px/s)...
constexpr float marchSpeedMax = 36.0f;
constexpr float cabinDoorY = 320.0f;      // middle of the cabin's front door
constexpr float transitionTime = 3.0f;    // players run off to the right and the screen fades...
constexpr float transitionRunTime = 2.0f; // ...running for this long, fading for the rest
constexpr float fadeInTime = 0.6f;        // new stage fades in

struct StageInfo {
    const char* title;
    const char* music;   // song for this stage (in starter/assets/)
    int totalEnemies;
    int waveSize;
    bool cabin;          // stage 3: the cabin takes up the right third of the map
    float introTime;     // banner + players running in from the left, before the first wave
    Vector2 hostStart;   // where each player runs to at the start of the stage
    Vector2 guestStart;
};

constexpr std::array<StageInfo, 3> stageInfo{{
    {"STAGE 1 - THE FOREST", "music.mp3", 12, 3, false, 2.0f, {110.0f, 290.0f}, {110.0f, 350.0f}},
    {"STAGE 2 - DEEPER IN", "music.mp3", 20, 5, false, 2.0f, {110.0f, 290.0f}, {110.0f, 350.0f}},
    {"STAGE 3 - THE CABIN", "final_stage.mp3", 36, 6, true, 3.0f, {790.0f, 300.0f}, {790.0f, 345.0f}},
}};
constexpr float entryX = -30.0f;            // players enter each stage from just off the left edge
constexpr float entryRunSpeed = 340.0f;     // how fast they run in
constexpr int stageCount = static_cast<int>(stageInfo.size());

// ---- Music: which song plays on each screen. Stage songs are in the stageInfo table above.
// All songs live in starter/assets/ (CMake copies every .mp3 there into the app).
constexpr const char* titleMusic = "starting_page.mp3"; // landing screen, loops until START
constexpr const char* stageClearMusic = "stage_clear.mp3"; // plays once when a stage is cleared
constexpr const char* deathMusic = "death.mp3";         // plays once when both players are down
constexpr float musicVolume = 0.6f;                     // 1.0 = full volume
constexpr Sint64 musicFadeMs = 800;                     // crossfade when the song changes

// ---- Sound effects: play over the top of the music
enum class Sound : uint8_t { EnemyHit, PlayerHit, Shotgun, Uzi, Count };
constexpr size_t soundCount = static_cast<size_t>(Sound::Count);
constexpr std::array<const char*, soundCount> soundFiles{{
    "uh.mp3",       // an enemy is shot
    "ah.mp3",       // a player is hit
    "shotgun.mp3",  // player 2's shotgun
    "uzi.mp3",      // player 1's rifle
}};
constexpr Uint64 soundMinGapMs = 60; // the same sound at most this often, so rapid fire doesn't turn into noise

// Title screen buttons (in 960x640 game coordinates)
constexpr SDL_FRect startButton{120.0f, 430.0f, 240.0f, 64.0f};
constexpr SDL_FRect swapSkinsButton{140.0f, 355.0f, 200.0f, 44.0f};
constexpr SDL_FRect powerUpButton{screenWidth - 210.0f, screenHeight - 275.0f, 195.0f, 58.0f};

SDL_FRect StartButtonForPhase(GamePhase) {
    return startButton; // START on the title, BACK TO TITLE on victory / game over
}

struct AppContext {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Gamepad* gamepad = nullptr;
    std::array<std::array<SDL_Texture*, 4>, 4> playerFrames{};
    std::array<std::array<SDL_Texture*, 4>, 4> player2Frames{};
    std::array<std::array<SDL_Texture*, 4>, 4> enemyFrames{};
    SDL_Texture* rifleTexture = nullptr;
    SDL_Texture* shotgunTexture = nullptr;
    SDL_Texture* pistolTexture = nullptr;
    SDL_Texture* uziTexture = nullptr;
    Facing facing = Facing::Down;
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
    Vector2 player{screenWidth * 0.5f, screenHeight * 0.5f};
    Vector2 aimDirection{1.0f, 0.0f};
    Vector2 stickInput{};
    Vector2 aimStickInput{};
    std::vector<Bullet> bullets;
    std::vector<Enemy> enemies;
    std::vector<Pickup> pickups;
    std::vector<Obstacle> obstacles;
    std::array<PlayerStatus, 2> players{}; // [0] host player, [1] guest player
    SceneArt sceneArt;
    std::mt19937 randomEngine{std::random_device{}()};
    Uint64 previousFrameTime = 0;
    float enemySpawnTimer = 0.0f;
    float fireTimer = 0.0f;
    float noAmmoTimer = 0.0f;
    float shotgunCooldown = 0.0f;   // seconds until the shotgun can fire again
    SDL_FingerID stickFinger = 0;
    SDL_FingerID aimFinger = 0;
    bool draggingStick = false;
    bool draggingAimStick = false;
    bool hasStickFinger = false;
    bool hasAimFinger = false;
    bool aimTapCandidate = false;
    bool shootHeld = false;
    bool shootRequested = false;
    bool gamepadShootWasDown = false;

    // Background music
    MIX_Mixer* mixer = nullptr;
    std::array<MIX_Track*, 2> musicTracks{};                     // two, so songs can crossfade
    size_t activeMusicTrack = 0;
    std::string currentMusic;                                    // file name of the song playing now
    std::vector<std::pair<std::string, MIX_Audio*>> loadedMusic; // each song is loaded once
    std::array<MIX_Audio*, soundCount> sounds{};
    std::array<Uint64, soundCount> soundLastPlayed{};
    // The host counts every sound it plays and sends the counts in each snapshot;
    // the guest plays a sound whenever a count changes. So both phones hear the same thing.
    std::array<uint8_t, soundCount> soundCounters{};
    std::array<uint8_t, soundCount> soundCountersHeard{};
    bool heardFirstSnapshot = false;

    // The other phone's player (received over USB)
    Vector2 remotePlayer{};
    Vector2 remoteAim{1.0f, 0.0f};
    Facing remoteFacing = Facing::Down;     // sent by the other phone with its position
    size_t remoteAnimationFrame = 0;
    Uint64 lastRemoteTime = 0;
    std::vector<uint8_t> receiveBuffer;

    // Game flow (decided by the phone in charge, copied to the guest in every snapshot)
    GamePhase phase = GamePhase::Title;
    int stage = 0;                    // 0, 1, 2
    float phaseTimer = 0.0f;          // seconds since the current phase started
    int enemiesSpawned = 0;           // this stage
    int enemiesLeft = 0;              // for the HUD (guest gets it from the host)
    float waveTimer = 0.0f;
    uint8_t hostSkin = 0;             // 0 = host uses "player" sprites, 1 = host uses "player2"
    std::vector<Wall> walls;          // cabin walls (stage 3 only)

    // USB link diagnostics (shown under the status line)
    bool wasConnected = false;
    int otherProtocol = -1;          // protocol version the other phone reported (-1 = not heard yet)
    Uint64 lastHelloSent = 0;
    int countPlayer = 0, countSnapshot = 0, countBad = 0, countRejected = 0; // this second
    int ratePlayer = 0, rateSnapshot = 0, totalBad = 0, totalRejected = 0;   // shown on screen
    Uint64 rateWindowStart = 0;

    std::vector<ScoreEntry> leaderboard; // the scoreboard: best 10 runs, already in rank order
    bool scoreRecorded = false;
    float runTime = 0.0f;                // seconds since START (host counts; guest gets it in snapshots)

    // Names. Each phone picks its own player's name; the other phone's arrives in its Player messages.
    std::string myName = "";             // empty until edited: then the default for my skin is used
    std::string remoteName = "";
};

// Am I the phone that runs the game (enemies, bullets, hits)?
// True for the USB host, and when playing alone.
bool IsInCharge() {
    return !usb::isConnected() || usb::isHost();
}

uint8_t MyOwnerId() {
    return IsInCharge() ? ownerHostPlayer : ownerGuestPlayer;
}

// The two phone roles can swap skins on the title screen. Weapon stats follow
// the selected sprite skin, not the USB host/guest owner index.
uint8_t SkinForOwner(const AppContext* app, uint8_t owner) {
    return owner == ownerHostPlayer ? app->hostSkin : static_cast<uint8_t>(1 - app->hostSkin);
}

void PlaySound(AppContext* app, Sound sound);     // sound effects, defined with the music code
void PlaySoundHere(AppContext* app, Sound sound);

int AmmoCapacityForOwner(const AppContext* app, uint8_t owner) {
    return SkinForOwner(app, owner) == 1 ? player2PistolAmmoCapacity : playerAmmoCapacity;
}

void ResetAmmoForSelectedSkins(AppContext* app) {
    for (size_t owner = 0; owner < app->players.size(); ++owner) {
        PlayerStatus& status = app->players[owner];
        status.ammo = AmmoCapacityForOwner(app, static_cast<uint8_t>(owner));
        status.ammoReloading = false;
        status.ammoReloadDelayLeft = 0.0f;
        status.ammoRegenTimer = 0.0f;
    }
}

void FireBullet(AppContext* app, Vector2 shooter, Vector2 aim, uint8_t owner, int damage = 1) {
    const Vector2 direction = Normalized(aim);
    Bullet bullet;
    bullet.position = {shooter.x + direction.x * (playerSize * 0.5f + 8.0f),
                       shooter.y + direction.y * (playerSize * 0.5f + 8.0f)};
    bullet.direction = direction;
    bullet.owner = owner;
    bullet.damage = damage;
    app->bullets.push_back(bullet);
}

[[maybe_unused]] void FireShotgunBurst(AppContext* app, Vector2 shooter, Vector2 aim, uint8_t owner) {
    const Vector2 direction = Normalized(aim);
    PlaySound(app, Sound::Shotgun); // one sound for all five pellets
    // One ammo round represents the entire five-pellet shotgun trigger pull.
    constexpr float halfSpread = shotgunSpreadRadians * 0.5f;
    for (int pellet = 0; pellet < shotgunPelletCount; ++pellet) {
        const float fraction = static_cast<float>(pellet) / (shotgunPelletCount - 1);
        const float angle = -halfSpread + fraction * shotgunSpreadRadians;
        const float cosine = std::cos(angle);
        const float sine = std::sin(angle);
        FireBullet(app, shooter,
                   {direction.x * cosine - direction.y * sine,
                    direction.x * sine + direction.y * cosine},
                   owner);
    }
}

void FirePlayerWeapon(AppContext* app, Vector2 shooter, Vector2 aim, uint8_t owner) {
    const bool pistol = SkinForOwner(app, owner) == 1;
    // Rifle: uzi.mp3. Pistol (no sound of its own yet): shotgun.mp3, so the two players sound different.
    PlaySound(app, pistol ? Sound::Shotgun : Sound::Uzi);
    const int damage = pistol ? player2PistolDamage : 1;
    FireBullet(app, shooter, aim, owner, damage);
}

bool ConsumeAmmo(AppContext* app, uint8_t owner) {
    PlayerStatus& status = app->players[owner];
    if (!status.IsAlive() || status.ammo <= 0) return false;
    --status.ammo;
    const int capacity = AmmoCapacityForOwner(app, owner);
    if (status.ammo < capacity) {
        status.ammoReloading = true;
        status.ammoReloadDelayLeft = ammoReloadDelay;
        status.ammoRegenTimer = ammoRegenInterval;
    } else {
        status.ammoReloading = false;
        status.ammoReloadDelayLeft = 0.0f;
        status.ammoRegenTimer = 0.0f;
    }
    return true;
}

void UpdateAmmo(PlayerStatus& status, int capacity, float deltaTime) {
    if (!status.ammoReloading) return;
    float timeAfterCooldown = deltaTime;
    if (status.ammoReloadDelayLeft > 0.0f) {
        if (deltaTime < status.ammoReloadDelayLeft) {
            status.ammoReloadDelayLeft -= deltaTime;
            return;
        }
        timeAfterCooldown -= status.ammoReloadDelayLeft;
        status.ammoReloadDelayLeft = 0.0f;
    }

    status.ammoRegenTimer -= timeAfterCooldown;
    while (status.ammoRegenTimer <= 0.0f && status.ammo < capacity) {
        ++status.ammo;
        status.ammoRegenTimer += ammoRegenInterval;
    }
    if (status.ammo >= capacity) {
        status.ammo = capacity;
        status.ammoReloading = false;
        status.ammoReloadDelayLeft = 0.0f;
        status.ammoRegenTimer = 0.0f;
    }
}

// ---- Names
const char* DefaultNameForSkin(uint8_t skin) {
    return skin == 0 ? maleDefaultName : femaleDefaultName;
}

std::string MyName(const AppContext* app) {
    return app->myName.empty() ? DefaultNameForSkin(SkinForOwner(app, MyOwnerId())) : app->myName;
}

// The name of player 1 (owner 0) or player 2 (owner 1), as shown on this phone.
std::string NameFor(const AppContext* app, uint8_t owner) {
    if (owner == MyOwnerId()) return MyName(app);
    return app->remoteName.empty() ? DefaultNameForSkin(SkinForOwner(app, owner)) : app->remoteName;
}

// Only letters/digits, exactly 3 of them (anything else becomes '-').
std::string CleanName(const std::string& name) {
    std::string clean;
    for (int i = 0; i < nameLength; ++i) {
        const char c = i < static_cast<int>(name.size()) ? name[i] : '-';
        clean += std::strchr(nameAlphabet, c) && c != '\0' ? c : '-';
    }
    return clean;
}

// Tap the arrow above/below a letter: step it through A-Z, 0-9.
void StepNameLetter(AppContext* app, int index, int step) {
    std::string name = MyName(app); // first edit starts from the default
    const int alphabetSize = static_cast<int>(std::strlen(nameAlphabet));
    const char* found = std::strchr(nameAlphabet, name[index]);
    const int current = found ? static_cast<int>(found - nameAlphabet) : 0;
    name[index] = nameAlphabet[(current + step + alphabetSize) % alphabetSize];
    app->myName = name;
}

// ---- Scoreboard (saved on each phone)
std::string ScoreboardPath() {
    char* prefPath = SDL_GetPrefPath("HackSheffield", "RubyRidge");
    if (!prefPath) {
        return "scoreboard.txt";
    }
    const std::string path = std::string(prefPath) + "scoreboard.txt";
    SDL_free(prefPath);
    return path;
}

// Completed runs first, fastest first; then DNF runs, most kills first.
bool RanksAbove(const ScoreEntry& a, const ScoreEntry& b) {
    if (a.completed != b.completed) return a.completed;
    if (a.completed) return a.seconds < b.seconds;
    return a.TotalKills() > b.TotalKills();
}

void SortScoreboard(AppContext* app) {
    std::stable_sort(app->leaderboard.begin(), app->leaderboard.end(), RanksAbove);
    if (app->leaderboard.size() > maxLeaderboardEntries) app->leaderboard.resize(maxLeaderboardEntries);
}

// File format, one run per line: P1NAME P2NAME completed(0/1) seconds p1Kills p2Kills
void LoadLeaderboard(AppContext* app) {
    app->leaderboard.clear();
    std::ifstream in(ScoreboardPath());
    ScoreEntry entry;
    int completed = 0;
    while (in >> entry.p1Name >> entry.p2Name >> completed >> entry.seconds >> entry.p1Kills >> entry.p2Kills) {
        entry.p1Name = CleanName(entry.p1Name);
        entry.p2Name = CleanName(entry.p2Name);
        entry.completed = completed != 0;
        entry.seconds = std::max(0.0f, entry.seconds);
        entry.p1Kills = std::max(0, entry.p1Kills);
        entry.p2Kills = std::max(0, entry.p2Kills);
        app->leaderboard.push_back(entry);
    }
    SortScoreboard(app);
}

void SaveLeaderboard(const AppContext* app) {
    std::ofstream out(ScoreboardPath(), std::ios::trunc);
    if (!out) {
        SDL_Log("Could not save scoreboard to %s", ScoreboardPath().c_str());
        return;
    }
    for (const ScoreEntry& entry : app->leaderboard) {
        out << entry.p1Name << ' ' << entry.p2Name << ' ' << (entry.completed ? 1 : 0) << ' '
            << entry.seconds << ' ' << entry.p1Kills << ' ' << entry.p2Kills << '\n';
    }
}

bool HasRemotePlayer(const AppContext* app); // defined further down

// The run just ended (completed = reached the victory screen). Adds it, re-ranks, keeps the best 10.
void RecordScore(AppContext* app, bool completed) {
    ScoreEntry entry;
    entry.p1Name = NameFor(app, ownerHostPlayer);
    entry.p2Name = HasRemotePlayer(app) ? NameFor(app, ownerGuestPlayer) : "---";
    entry.completed = completed;
    entry.seconds = app->runTime;
    entry.p1Kills = app->players[ownerHostPlayer].kills;
    entry.p2Kills = app->players[ownerGuestPlayer].kills;
    entry.latest = true;
    for (ScoreEntry& old : app->leaderboard) old.latest = false;
    app->leaderboard.push_back(entry);
    SortScoreboard(app);
    SaveLeaderboard(app);
}

// 272.4 seconds -> "4:32"
std::string FormatTime(float seconds) {
    const int total = static_cast<int>(seconds);
    char text[16];
    SDL_snprintf(text, sizeof(text), "%d:%02d", total / 60, total % 60);
    return text;
}

// ============================================================================
// USB messages
//
// Every message is: [0xA5 marker][type: 1 byte][payload length: 2 bytes][payload]
// The marker lets the reader find the start of the next message again if anything ever gets out of step.
//
//   Player   (both ways)     position, aim, facing, walk frame, ammo/reload state
//   Fire     (guest -> host) "I pressed shoot": x, y, aimX, aimY
//   Snapshot (host -> guest) game phase/stage/skins, then every enemy and bullet, so the guest
//                            draws exactly what the host has (sent on the title screen too)
//
// The host is in charge: only it moves enemies and bullets and decides hits.
// That way both screens always agree (important later for enemy bullets and lives).
// ============================================================================
enum MessageType : uint8_t {
    messagePlayer = 1,
    messageFire = 2,
    messageSnapshot = 3,
    messageHello = 4,    // "I'm running protocol version N" - sent every second
    messageUsePowerUp = 5,
};

// Bump this whenever any message layout changes, so mismatched builds are spotted on screen.
constexpr uint8_t protocolVersion = 9; // 9: enemy max HP in the snapshot (stage 3 final wave)
constexpr uint8_t messageMarker = 0xA5;
constexpr size_t maxMessageLength = 32768;

constexpr size_t maxSnapshotBullets = 500;
constexpr size_t maxSnapshotEnemies = 200;
constexpr size_t maxSnapshotPickups = 100;

// Packs numbers into bytes.
struct MessageWriter {
    std::vector<uint8_t> bytes;
    void U8(uint8_t value) { bytes.push_back(value); }
    void U16(uint16_t value) { U8(value & 0xFF); U8(value >> 8); }
    void F32(float value) {
        uint8_t raw[4];
        std::memcpy(raw, &value, 4);
        bytes.insert(bytes.end(), raw, raw + 4);
    }
    void Vec(Vector2 value) { F32(value.x); F32(value.y); }
};

// Unpacks numbers from bytes. If the message is too short, ok becomes false.
struct MessageReader {
    const uint8_t* data;
    size_t remaining;
    bool ok = true;
    uint8_t U8() {
        if (remaining < 1) { ok = false; return 0; }
        --remaining;
        return *data++;
    }
    uint16_t U16() {
        const uint16_t low = U8();
        const uint16_t high = U8();
        return static_cast<uint16_t>(low | (high << 8));
    }
    float F32() {
        if (remaining < 4) { ok = false; return 0.0f; }
        float value;
        std::memcpy(&value, data, 4);
        data += 4;
        remaining -= 4;
        return value;
    }
    Vector2 Vec() {
        const float x = F32();
        const float y = F32();
        return {x, y};
    }
};

void SendMessage(MessageType type, const MessageWriter& payload) {
    std::vector<uint8_t> message;
    message.reserve(4 + payload.bytes.size());
    message.push_back(messageMarker);
    message.push_back(type);
    message.push_back(static_cast<uint8_t>(payload.bytes.size() & 0xFF));
    message.push_back(static_cast<uint8_t>(payload.bytes.size() >> 8));
    message.insert(message.end(), payload.bytes.begin(), payload.bytes.end());
    usb::send(message.data(), message.size());
}

void SendMyPlayer(const AppContext* app) {
    MessageWriter w;
    w.Vec(app->player);
    w.Vec(app->aimDirection);
    w.U8(static_cast<uint8_t>(app->facing));        // so the other phone draws our sprite
    w.U8(static_cast<uint8_t>(app->animationFrame)); // exactly as we see it
    const PlayerStatus& status = app->players[MyOwnerId()];
    w.U8(static_cast<uint8_t>(status.ammo));
    w.U8(status.ammoReloading ? 1 : 0);
    w.U16(static_cast<uint16_t>(std::clamp(status.ammoReloadDelayLeft, 0.0f, ammoReloadDelay) * 1000.0f));
    w.U16(static_cast<uint16_t>(std::clamp(status.ammoRegenTimer, 0.0f, ammoRegenInterval) * 1000.0f));
    const std::string name = MyName(app);
    for (int i = 0; i < nameLength; ++i) w.U8(static_cast<uint8_t>(name[i]));
    SendMessage(messagePlayer, w);
}

void SendHello() {
    MessageWriter w;
    w.U8(protocolVersion);
    SendMessage(messageHello, w);
}

void SendFire(const AppContext* app) {
    MessageWriter w;
    w.Vec(app->player);
    w.Vec(app->aimDirection);
    SendMessage(messageFire, w);
}

bool ActivatePowerUp(AppContext* app, uint8_t owner) {
    PlayerStatus& status = app->players[owner];
    if (status.heldPowerUp == PowerUpType::none || status.activePowerUp != PowerUpType::none
        || !status.IsAlive()) return false;
    status.activePowerUp = status.heldPowerUp;
    status.heldPowerUp = PowerUpType::none;
    status.activePowerUpTimer = PowerUpDuration(status.activePowerUp);
    status.uziFireTimer = 0.0f;
    return true;
}

void RequestPowerUpUse(AppContext* app) {
    const uint8_t owner = MyOwnerId();
    PlayerStatus& status = app->players[owner];
    if (app->phase != GamePhase::Playing || !status.IsAlive()
        || status.heldPowerUp == PowerUpType::none || status.activePowerUp != PowerUpType::none) return;
    if (IsInCharge()) {
        ActivatePowerUp(app, owner);
        return;
    }

    const PowerUpType type = status.heldPowerUp;
    status.heldPowerUp = PowerUpType::none;
    status.activePowerUp = type; // respond immediately; host snapshots remain authoritative
    status.activePowerUpTimer = PowerUpDuration(type);
    status.uziFireTimer = 0.0f;
    MessageWriter w;
    SendMessage(messageUsePowerUp, w);
}

void SendSnapshot(const AppContext* app) {
    MessageWriter w;
    // Game flow
    w.U8(static_cast<uint8_t>(app->phase));
    w.U8(static_cast<uint8_t>(app->stage));
    w.U8(app->hostSkin);
    w.F32(app->phaseTimer);
    w.U16(static_cast<uint16_t>(std::max(app->enemiesLeft, 0)));
    w.F32(app->runTime);
    // Both players' health, ammo, and kills
    for (const PlayerStatus& status : app->players) {
        w.U8(static_cast<uint8_t>(std::max(status.hp, 0)));
        w.U8(status.invulnerable > 0.0f ? 1 : 0);
        w.U16(static_cast<uint16_t>(std::max(status.respawn, 0.0f) * 1000.0f));
        w.U8(static_cast<uint8_t>(status.ammo));
        w.U8(status.ammoReloading ? 1 : 0);
        w.U16(static_cast<uint16_t>(std::clamp(status.ammoReloadDelayLeft, 0.0f, ammoReloadDelay) * 1000.0f));
        w.U16(static_cast<uint16_t>(std::clamp(status.ammoRegenTimer, 0.0f, ammoRegenInterval) * 1000.0f));
        w.U8(static_cast<uint8_t>(status.heldPowerUp));
        w.U8(static_cast<uint8_t>(status.activePowerUp));
        w.U16(static_cast<uint16_t>(std::clamp(status.activePowerUpTimer, 0.0f, shotgunPowerUpDuration) * 1000.0f));
        w.U16(static_cast<uint16_t>(std::clamp(status.uziAngle, 0.0f, 6.2831853f) * 1000.0f));
        w.U16(static_cast<uint16_t>(std::max(status.kills, 0)));
    }
    // Trees and rocks
    w.U16(static_cast<uint16_t>(app->obstacles.size()));
    for (const Obstacle& obstacle : app->obstacles) {
        w.Vec(obstacle.position);
        w.U8(static_cast<uint8_t>(obstacle.type));
        w.U8(static_cast<uint8_t>(std::max(obstacle.hp, 0)));
        w.U8(obstacle.hitFlash > 0.0f ? 1 : 0);
    }
    // Enemies
    const size_t enemyCount = std::min(app->enemies.size(), maxSnapshotEnemies);
    w.U16(static_cast<uint16_t>(enemyCount));
    for (size_t i = 0; i < enemyCount; ++i) {
        w.Vec(app->enemies[i].position);
        w.Vec(app->enemies[i].direction);
        w.U8(static_cast<uint8_t>(std::max(app->enemies[i].hp, 0)));
        w.U8(static_cast<uint8_t>(std::clamp(app->enemies[i].maxHp, 1, 255)));
        w.U8(app->enemies[i].hitFlash > 0.0f ? 1 : 0);
    }
    const size_t bulletCount = std::min(app->bullets.size(), maxSnapshotBullets);
    w.U16(static_cast<uint16_t>(bulletCount));
    for (size_t i = 0; i < bulletCount; ++i) {
        w.Vec(app->bullets[i].position);
        w.Vec(app->bullets[i].direction);
        w.U8(app->bullets[i].owner);
        w.U8(static_cast<uint8_t>(std::clamp(app->bullets[i].damage, 1, 255)));
    }
    const size_t pickupCount = std::min(app->pickups.size(), maxSnapshotPickups);
    w.U16(static_cast<uint16_t>(pickupCount));
    for (size_t i = 0; i < pickupCount; ++i) {
        w.Vec(app->pickups[i].position);
        w.U8(static_cast<uint8_t>(app->pickups[i].type));
    }
    for (uint8_t count : app->soundCounters) w.U8(count);
    SendMessage(messageSnapshot, w);
}

void SetupStage(AppContext* app, int stage); // defined further down, with the levels

void HandleMessage(AppContext* app, uint8_t type, MessageReader& r) {
    if (type == messagePlayer) {
        const Vector2 position = r.Vec();
        const Vector2 aim = r.Vec();
        if (r.ok) {
            app->remotePlayer = position;
            app->remoteAim = aim;
            app->lastRemoteTime = SDL_GetTicks();
            app->countPlayer++;
            if (r.remaining >= 2) { // facing + walk frame (newer builds)
                app->remoteFacing = static_cast<Facing>(std::min<uint8_t>(r.U8(), 3));
                app->remoteAnimationFrame = std::min<size_t>(r.U8(), 3);
            }
            if (r.remaining >= 6) { // remote magazine state
                const uint8_t ammo = r.U8();
                const bool reloading = r.U8() != 0;
                const float reloadDelayLeft = r.U16() / 1000.0f;
                const float regenTimer = r.U16() / 1000.0f;
                // The host is in charge of everyone's ammo, so it ignores what the guest reports.
                if (!IsInCharge()) {
                    const uint8_t remoteOwner = MyOwnerId() == ownerHostPlayer ? ownerGuestPlayer : ownerHostPlayer;
                    PlayerStatus& remoteStatus = app->players[remoteOwner];
                    remoteStatus.ammo = std::min<int>(ammo, AmmoCapacityForOwner(app, remoteOwner));
                    remoteStatus.ammoReloading = reloading;
                    remoteStatus.ammoReloadDelayLeft = reloadDelayLeft;
                    remoteStatus.ammoRegenTimer = regenTimer;
                }
            }
            if (r.remaining >= static_cast<size_t>(nameLength)) { // the other player's name
                std::string name;
                for (int i = 0; i < nameLength; ++i) name += static_cast<char>(r.U8());
                app->remoteName = CleanName(name);
            }
        } else {
            app->countRejected++;
        }
    } else if (type == messageHello) {
        const uint8_t version = r.U8();
        if (r.ok) app->otherProtocol = version;
    } else if (type == messageUsePowerUp && IsInCharge()) {
        ActivatePowerUp(app, ownerGuestPlayer);
    } else if (type == messageFire && IsInCharge()) {
        // The guest pressed shoot: the host creates the bullet.
        const Vector2 position = r.Vec();
        const Vector2 aim = r.Vec();
        PlayerStatus& guest = app->players[ownerGuestPlayer];
        if (r.ok && app->phase == GamePhase::Playing) {
            if (guest.activePowerUp == PowerUpType::shotgun) {
                FireShotgunBurst(app, position, aim, ownerGuestPlayer);
            } else if (guest.activePowerUp != PowerUpType::uzi
                       && ConsumeAmmo(app, ownerGuestPlayer)) {
                FirePlayerWeapon(app, position, aim, ownerGuestPlayer);
            }
        }
    } else if (type == messageSnapshot && !IsInCharge()) {
        // The host's view of the world replaces ours.
        const uint8_t phase = r.U8();
        const uint8_t stage = r.U8();
        const uint8_t hostSkin = r.U8();
        const float phaseTimer = r.F32();
        const uint16_t enemiesLeft = r.U16();
        const float runTime = r.F32();
        std::array<PlayerStatus, 2> players{};
        for (PlayerStatus& status : players) {
            status.hp = r.U8();
            status.invulnerable = r.U8() ? 0.1f : 0.0f;
            status.respawn = r.U16() / 1000.0f;
            const uint8_t owner = static_cast<uint8_t>(&status - players.data());
            const uint8_t skin = owner == ownerHostPlayer ? (hostSkin & 1) : static_cast<uint8_t>(1 - (hostSkin & 1));
            const int capacity = skin == 1 ? player2PistolAmmoCapacity : playerAmmoCapacity;
            status.ammo = std::min<int>(r.U8(), capacity);
            status.ammoReloading = r.U8() != 0;
            status.ammoReloadDelayLeft = r.U16() / 1000.0f;
            status.ammoRegenTimer = r.U16() / 1000.0f;
            const uint8_t held = r.U8();
            const uint8_t active = r.U8();
            status.heldPowerUp = held <= static_cast<uint8_t>(PowerUpType::uzi)
                ? static_cast<PowerUpType>(held) : PowerUpType::none;
            status.activePowerUp = active == static_cast<uint8_t>(PowerUpType::shotgun)
                    || active == static_cast<uint8_t>(PowerUpType::uzi)
                ? static_cast<PowerUpType>(active) : PowerUpType::none;
            status.activePowerUpTimer = r.U16() / 1000.0f;
            status.uziAngle = r.U16() / 1000.0f;
            status.kills = r.U16();
        }
        std::vector<Obstacle> obstacles(r.U16());
        for (Obstacle& obstacle : obstacles) {
            obstacle.position = r.Vec();
            const uint8_t type = r.U8();
            obstacle.type = type < static_cast<uint8_t>(ObstacleType::Count)
                ? static_cast<ObstacleType>(type) : ObstacleType::Fir;
            obstacle.hp = r.U8();
            obstacle.hitFlash = r.U8() ? hitFlashTime : 0.0f;
        }
        std::vector<Enemy> enemies(r.U16());
        for (Enemy& enemy : enemies) {
            enemy.position = r.Vec();
            enemy.direction = r.Vec();
            enemy.hp = r.U8();
            enemy.maxHp = std::max<int>(r.U8(), 1);
            enemy.hitFlash = r.U8() ? hitFlashTime : 0.0f;
        }
        std::vector<Bullet> bullets(r.U16());
        for (Bullet& bullet : bullets) {
            bullet.position = r.Vec();
            bullet.direction = r.Vec();
            bullet.owner = r.U8();
            bullet.damage = std::max<int>(r.U8(), 1);
        }
        std::vector<Pickup> pickups(r.U16());
        for (Pickup& pickup : pickups) {
            pickup.position = r.Vec();
            const uint8_t type = r.U8();
            pickup.type = type >= static_cast<uint8_t>(PowerUpType::health)
                    && type <= static_cast<uint8_t>(PowerUpType::uzi)
                ? static_cast<PowerUpType>(type) : PowerUpType::health;
        }
        std::array<uint8_t, soundCount> soundCounters{};
        for (uint8_t& count : soundCounters) count = r.U8();
        if (r.ok && phase <= static_cast<uint8_t>(GamePhase::GameOver) && stage < stageCount) {
            // Play every sound the host played since the last snapshot.
            for (size_t i = 0; i < soundCount; ++i) {
                if (app->heardFirstSnapshot && soundCounters[i] != app->soundCountersHeard[i]) {
                    PlaySoundHere(app, static_cast<Sound>(i));
                }
            }
            app->soundCountersHeard = soundCounters;
            app->heardFirstSnapshot = true;
            const GamePhase newPhase = static_cast<GamePhase>(phase);
            // Host started the game or moved to the next stage: set up that stage here too
            // (puts our player at the start, builds the cabin walls, clears old bullets).
            const bool gameStarted = newPhase == GamePhase::Playing
                && IsMenuPhase(app->phase);
            if (gameStarted) {
                app->scoreRecorded = false;
            }
            if (gameStarted || stage != app->stage) {
                SetupStage(app, stage);
            }
            const bool runEnded = newPhase == GamePhase::Victory || newPhase == GamePhase::GameOver;
            app->runTime = runTime;
            if (runEnded && app->phase != newPhase && !app->scoreRecorded) {
                app->players = players; // final kill counts
                RecordScore(app, newPhase == GamePhase::Victory);
                app->scoreRecorded = true;
            }
            app->phase = newPhase;
            app->phaseTimer = phaseTimer;
            app->hostSkin = hostSkin & 1;
            app->enemiesLeft = enemiesLeft;
            app->players = players;
            app->obstacles = std::move(obstacles);
            app->enemies = std::move(enemies);
            app->bullets = std::move(bullets);
            app->pickups = std::move(pickups);
            app->countSnapshot++;
        } else {
            app->countRejected++; // wrong layout: usually the other phone has a different build
        }
    }
    // Unknown message types are skipped, so newer builds can add messages safely.
}

void ProcessIncomingMessages(AppContext* app) {
    // New connection: forget anything left over from the last one, so we start in step.
    const bool connected = usb::isConnected();
    if (connected != app->wasConnected) {
        app->wasConnected = connected;
        app->receiveBuffer.clear();
        app->lastRemoteTime = 0;
        app->otherProtocol = -1;
        app->lastHelloSent = 0;
    }

    std::vector<uint8_t> incoming = usb::takeIncoming();
    std::vector<uint8_t>& buffer = app->receiveBuffer;
    buffer.insert(buffer.end(), incoming.begin(), incoming.end());

    // USB can split or merge messages, so collect bytes and pull out whole messages.
    // If something doesn't look like a message start, skip a byte and look again (self-healing).
    size_t offset = 0;
    while (buffer.size() - offset >= 4) {
        const uint8_t marker = buffer[offset];
        const uint8_t type = buffer[offset + 1];
        const size_t length = buffer[offset + 2] | (buffer[offset + 3] << 8);
        if (marker != messageMarker || type < messagePlayer || type > messageUsePowerUp || length > maxMessageLength) {
            ++offset;
            app->countBad++;
            continue;
        }
        if (buffer.size() - offset - 4 < length) {
            break; // rest of this message hasn't arrived yet
        }
        MessageReader reader{buffer.data() + offset + 4, length};
        HandleMessage(app, type, reader);
        offset += 4 + length;
    }
    buffer.erase(buffer.begin(), buffer.begin() + offset);
    if (buffer.size() > 4 * maxMessageLength) buffer.clear(); // never let junk pile up

    // Tell the other phone which version we are, once a second.
    const Uint64 now = SDL_GetTicks();
    if (connected && now - app->lastHelloSent >= 1000) {
        SendHello();
        app->lastHelloSent = now;
    }
    // Messages per second, for the on-screen diagnostics.
    if (now - app->rateWindowStart >= 1000) {
        app->ratePlayer = app->countPlayer;
        app->rateSnapshot = app->countSnapshot;
        app->totalBad += app->countBad;
        app->totalRejected += app->countRejected;
        app->countPlayer = app->countSnapshot = app->countBad = app->countRejected = 0;
        app->rateWindowStart = now;
    }
}

// Full path to a file we ship with the game (music, images...).
// Android: files sit at the root of the app's assets. Desktop: next to the executable.
std::string AssetPath(const char* fileName) {
#ifdef __ANDROID__
    return fileName;
#else
    const char* base = SDL_GetBasePath();
    return std::string(base ? base : "") + fileName;
#endif
}

SDL_Texture* LoadWeaponTexture(SDL_Renderer* renderer, const char* fileName) {
    const std::string path = AssetPath(fileName);
    SDL_Texture* texture = IMG_LoadTexture(renderer, path.c_str());
    if (!texture) SDL_Log("Could not load weapon sprite %s: %s", path.c_str(), SDL_GetError());
    return texture;
}

// ============================================================================
// Music: one song per screen/stage, crossfading when it changes. If anything fails
// (no audio device, missing file), the game just carries on without that song.
// ============================================================================
void StartAudio(AppContext* app) {
    if (!MIX_Init()) {
        SDL_Log("MIX_Init failed: %s", SDL_GetError());
        return;
    }
    app->mixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (!app->mixer) {
        SDL_Log("MIX_CreateMixerDevice failed: %s", SDL_GetError());
        return;
    }
    for (MIX_Track*& track : app->musicTracks) {
        track = MIX_CreateTrack(app->mixer);
        if (track) MIX_SetTrackGain(track, musicVolume);
    }
    // Sound effects are short, so unpack them now (predecode = true): no delay when they play.
    for (size_t i = 0; i < soundCount; ++i) {
        app->sounds[i] = MIX_LoadAudio(app->mixer, AssetPath(soundFiles[i]).c_str(), true);
        if (!app->sounds[i]) SDL_Log("Could not load %s: %s", soundFiles[i], SDL_GetError());
    }
}

// Play a sound effect on this phone only.
void PlaySoundHere(AppContext* app, Sound sound) {
    const size_t i = static_cast<size_t>(sound);
    if (!app->mixer || !app->sounds[i]) return;
    const Uint64 now = SDL_GetTicks();
    if (app->soundLastPlayed[i] != 0 && now - app->soundLastPlayed[i] < soundMinGapMs) return;
    app->soundLastPlayed[i] = now;
    MIX_PlayAudio(app->mixer, app->sounds[i]); // fire and forget, mixes over the music
}

// Something happened in the game (host only): play it here, and count it so the guest plays it too.
void PlaySound(AppContext* app, Sound sound) {
    PlaySoundHere(app, sound);
    app->soundCounters[static_cast<size_t>(sound)]++;
}

MIX_Audio* GetMusic(AppContext* app, const std::string& file) {
    for (const auto& [name, audio] : app->loadedMusic) {
        if (name == file) return audio;
    }
    // predecode = false: stream the mp3 instead of unpacking the whole song into memory
    MIX_Audio* audio = MIX_LoadAudio(app->mixer, AssetPath(file.c_str()).c_str(), false);
    if (!audio) SDL_Log("Could not load %s: %s", file.c_str(), SDL_GetError());
    app->loadedMusic.push_back({file, audio}); // remember failures too, so we don't retry every frame
    return audio;
}

struct MusicChoice {
    const char* file;
    bool loop;
};

MusicChoice MusicFor(const AppContext* app) {
    switch (app->phase) {
    case GamePhase::Title: return {titleMusic, true};
    case GamePhase::Playing: return {stageInfo[app->stage].music, true};
    case GamePhase::Transition: return {stageClearMusic, false}; // run to the next stage
    case GamePhase::Victory: return {stageClearMusic, false};    // last stage cleared
    case GamePhase::GameOver: return {deathMusic, false};
    }
    return {titleMusic, true};
}

// Called every frame: if the screen/stage now wants a different song, crossfade to it.
// The guest follows the host's phase and stage, so both phones switch songs together.
void UpdateMusic(AppContext* app) {
    if (!app->mixer || !app->musicTracks[0] || !app->musicTracks[1]) return;
    const MusicChoice choice = MusicFor(app);
    const std::string wanted = choice.file;
    if (wanted == app->currentMusic) return;
    app->currentMusic = wanted;

    MIX_Track* oldTrack = app->musicTracks[app->activeMusicTrack];
    MIX_StopTrack(oldTrack, MIX_TrackMSToFrames(oldTrack, musicFadeMs)); // fade the old song out

    MIX_Audio* audio = GetMusic(app, wanted);
    if (!audio) return;
    app->activeMusicTrack = 1 - app->activeMusicTrack;
    MIX_Track* track = app->musicTracks[app->activeMusicTrack];
    MIX_SetTrackAudio(track, audio);
    SDL_PropertiesID options = SDL_CreateProperties();
    SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, choice.loop ? -1 : 0); // -1 = loop forever
    if (choice.loop) SDL_SetNumberProperty(options, MIX_PROP_PLAY_FADE_IN_MILLISECONDS_NUMBER, musicFadeMs);
    MIX_PlayTrack(track, options);
    SDL_DestroyProperties(options);
}

bool HasRemotePlayer(const AppContext* app) {
    // Show the other player only while messages are actually arriving.
    return usb::isConnected() && app->lastRemoteTime != 0
        && SDL_GetTicks() - app->lastRemoteTime < 1000;
}

Vector2 StickCenter() {
    return {105.0f, screenHeight - 105.0f};
}

Vector2 AimStickCenter() {
    return {screenWidth - 100.0f, screenHeight - 100.0f};
}

bool LoadSpriteFrames(AppContext* app,
                      std::array<std::array<SDL_Texture*, 4>, 4>& frames,
                      const char* prefix) {
    constexpr std::array<const char*, 4> directions{"down", "left", "right", "up"};
    for (size_t direction = 0; direction < directions.size(); ++direction) {
        for (size_t frame = 0; frame < frames[direction].size(); ++frame) {
            const std::string stem = std::string(prefix) + "_" + directions[direction] + "_" + std::to_string(frame + 1);
            // Just try to open each possible file. (std::filesystem::exists can't see inside
            // the Android app package, but IMG_Load can, because it reads through SDL.)
            std::filesystem::path path;
            SDL_Surface* loaded = nullptr;
            for (const char* extension : {".png", ".jpg", ".jpeg"}) {
                const std::string candidate = AssetPath(("player_tiles/" + stem + extension).c_str());
                loaded = IMG_Load(candidate.c_str());
                if (loaded) {
                    path = candidate;
                    break;
                }
            }
            if (!loaded) {
                SDL_Log("Missing player frame %s (.png, .jpg, or .jpeg): %s", stem.c_str(), SDL_GetError());
                return false;
            }
            SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
            SDL_DestroySurface(loaded);
            if (!rgba) {
                SDL_Log("Could not prepare player frame %s: %s", path.string().c_str(), SDL_GetError());
                return false;
            }
            const SDL_PixelFormatDetails* format = SDL_GetPixelFormatDetails(rgba->format);
            const bool isJpeg = path.extension() == ".jpg" || path.extension() == ".jpeg";
            if (isJpeg && SDL_LockSurface(rgba)) {
                for (int y = 0; y < rgba->h; ++y) {
                    auto* row = reinterpret_cast<Uint32*>(static_cast<Uint8*>(rgba->pixels) + y * rgba->pitch);
                    for (int x = 0; x < rgba->w; ++x) {
                        Uint8 red, green, blue, alpha;
                        SDL_GetRGBA(row[x], format, nullptr, &red, &green, &blue, &alpha);
                        // The supplied JPGs have a near-white paper background.
                        if (red > 232 && green > 232 && blue > 232) {
                            row[x] = SDL_MapRGBA(format, nullptr, red, green, blue, 0);
                        }
                    }
                }
                SDL_UnlockSurface(rgba);
            }
            frames[direction][frame] = SDL_CreateTextureFromSurface(app->renderer, rgba);
            SDL_DestroySurface(rgba);
            if (!frames[direction][frame]) {
                SDL_Log("Could not create %s texture %s: %s", prefix, path.string().c_str(), SDL_GetError());
                return false;
            }
            SDL_SetTextureBlendMode(frames[direction][frame], SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(frames[direction][frame], SDL_SCALEMODE_NEAREST);
        }
    }
    return true;
}

void DestroySpriteFrames(std::array<std::array<SDL_Texture*, 4>, 4>& frames) {
    for (auto& direction : frames) {
        for (SDL_Texture*& frame : direction) {
            if (frame) SDL_DestroyTexture(frame);
            frame = nullptr;
        }
    }
}

void UpdatePlayerAnimation(AppContext* app, Vector2 movement, float deltaTime) {
    if (std::abs(movement.x) > std::abs(movement.y)) {
        app->facing = movement.x < 0.0f ? Facing::Left : Facing::Right;
    } else if (std::abs(movement.y) > 0.0001f) {
        app->facing = movement.y < 0.0f ? Facing::Up : Facing::Down;
    }

    if (Length(movement) <= 0.12f) {
        app->animationFrame = 0;
        app->animationTimer = 0.0f;
        return;
    }

    app->animationTimer += deltaTime;
    while (app->animationTimer >= playerAnimationFrameTime) {
        app->animationTimer -= playerAnimationFrameTime;
        app->animationFrame = (app->animationFrame + 1) % 4;
    }
}

bool IsInsideCircle(float x, float y, Vector2 center, float radius) {
    const float dx = x - center.x;
    const float dy = y - center.y;
    return dx * dx + dy * dy <= radius * radius;
}

void UpdateStick(AppContext* app, float x, float y) {
    const Vector2 center = StickCenter();
    Vector2 offset{x - center.x, y - center.y};
    const float distance = Length(offset);
    if (distance <= stickDeadZone) {
        app->stickInput = {};
        return;
    }

    const float clampedDistance = std::min(distance, stickRadius);
    app->stickInput = {
        offset.x / distance * (clampedDistance / stickRadius),
        offset.y / distance * (clampedDistance / stickRadius)
    };
}

void UpdateAimStick(AppContext* app, float x, float y) {
    const Vector2 center = AimStickCenter();
    const Vector2 offset{x - center.x, y - center.y};
    const float distance = Length(offset);
    if (distance <= stickDeadZone) {
        app->aimStickInput = {};
    } else {
        const float clampedDistance = std::min(distance, stickRadius);
        app->aimStickInput = {offset.x / distance * (clampedDistance / stickRadius),
                              offset.y / distance * (clampedDistance / stickRadius)};
        app->aimDirection = Normalized(offset);
    }
    if (distance > aimTapRadius) {
        app->aimTapCandidate = false;
    }
}

void DrawCircle(SDL_Renderer* renderer, Vector2 center, float radius) {
    for (int y = -static_cast<int>(radius); y <= static_cast<int>(radius); ++y) {
        const float x = std::sqrt(std::max(0.0f, radius * radius - y * y));
        SDL_RenderLine(renderer, center.x - x, center.y + y,
                       center.x + x, center.y + y);
    }
}

void DrawFilledRect(SDL_Renderer* renderer, float x, float y, float width, float height) {
    const SDL_FRect rect{x, y, width, height};
    SDL_RenderFillRect(renderer, &rect);
}

float RandomFloat(AppContext* app, float minimum, float maximum) {
    return std::uniform_real_distribution<float>(minimum, maximum)(app->randomEngine);
}

float Distance(Vector2 a, Vector2 b) {
    return Length({a.x - b.x, a.y - b.y});
}

bool AimAtNearestEnemy(AppContext* app) {
    if (app->enemies.empty()) return false;
    const Enemy* nearest = nullptr;
    float nearestDistance = std::numeric_limits<float>::max();
    for (const Enemy& enemy : app->enemies) {
        const float distance = Distance(app->player, enemy.position);
        if (distance < nearestDistance) {
            nearest = &enemy;
            nearestDistance = distance;
        }
    }
    if (!nearest) return false;
    app->aimDirection = Normalized({nearest->position.x - app->player.x,
                                    nearest->position.y - app->player.y});
    return true;
}

// ============================================================================
// Scenes: background + trees/rocks. Art lives in scenes/<name>/ (copied into the app by CMake).
// ============================================================================
SDL_Texture* LoadSceneTexture(SDL_Renderer* renderer, const std::string& sceneFolder, const char* file) {
    const std::string path = AssetPath(("scenes/" + sceneFolder + "/" + file).c_str());
    SDL_Texture* texture = IMG_LoadTexture(renderer, path.c_str());
    if (!texture) {
        SDL_Log("Could not load %s: %s", path.c_str(), SDL_GetError()); // game falls back to shapes
    }
    return texture;
}

void FreeSceneArt(SceneArt& art) {
    auto destroy = [](SDL_Texture*& texture) {
        if (texture) SDL_DestroyTexture(texture);
        texture = nullptr;
    };
    destroy(art.background);
    for (SDL_Texture*& texture : art.obstacles) destroy(texture);
    destroy(art.stump);
    destroy(art.rubble);
    destroy(art.cabinFloor);
    destroy(art.cabinWall);
}

void LoadSceneArt(AppContext* app, const std::string& sceneFolder) {
    FreeSceneArt(app->sceneArt);
    SceneArt& art = app->sceneArt;
    art.background = LoadSceneTexture(app->renderer, sceneFolder, "background.png");
    for (size_t i = 0; i < art.obstacles.size(); ++i) {
        art.obstacles[i] = LoadSceneTexture(app->renderer, sceneFolder, obstacleInfo[i].file);
    }
    art.stump = LoadSceneTexture(app->renderer, sceneFolder, "stump.png");
    art.rubble = LoadSceneTexture(app->renderer, sceneFolder, "rubble.png");
    art.cabinFloor = LoadSceneTexture(app->renderer, "cabin", "cabin_floor.png");
    art.cabinWall = LoadSceneTexture(app->renderer, "cabin", "cabin_wall.png");
}

void AddObstacle(AppContext* app, ObstacleType type, float x, float y) {
    app->obstacles.push_back({{x, y}, type, InfoFor(type).maxHp, 0.0f});
}

// Kaniksu National Forest: cedar, fir and golden larch, with granite boulders.
// Kept clear of the centre (where players start) and the two touch controls in the bottom corners.
void BuildKaniksuLevel(AppContext* app) {
    app->obstacles.clear();
    AddObstacle(app, ObstacleType::Cedar, 170.0f, 140.0f);
    AddObstacle(app, ObstacleType::Fir, 330.0f, 90.0f);
    AddObstacle(app, ObstacleType::Larch, 620.0f, 115.0f);
    AddObstacle(app, ObstacleType::Cedar, 800.0f, 160.0f);
    AddObstacle(app, ObstacleType::Fir, 250.0f, 300.0f);
    AddObstacle(app, ObstacleType::RockLarge, 410.0f, 215.0f);
    AddObstacle(app, ObstacleType::RockSmall, 565.0f, 245.0f);
    AddObstacle(app, ObstacleType::Larch, 710.0f, 335.0f);
    AddObstacle(app, ObstacleType::RockSmall, 830.0f, 290.0f);
    AddObstacle(app, ObstacleType::Fir, 370.0f, 440.0f);
    AddObstacle(app, ObstacleType::RockLarge, 610.0f, 455.0f);
    AddObstacle(app, ObstacleType::Cedar, 135.0f, 400.0f);
}

// Stage 2: the same forest, but more open - fewer trees and rocks to hide behind.
void BuildSparseForestLevel(AppContext* app) {
    app->obstacles.clear();
    AddObstacle(app, ObstacleType::Fir, 280.0f, 140.0f);
    AddObstacle(app, ObstacleType::RockSmall, 500.0f, 110.0f);
    AddObstacle(app, ObstacleType::Larch, 770.0f, 190.0f);
    AddObstacle(app, ObstacleType::Cedar, 600.0f, 330.0f);
    AddObstacle(app, ObstacleType::RockLarge, 380.0f, 460.0f);
    AddObstacle(app, ObstacleType::Fir, 830.0f, 400.0f);
}

// Stage 3: the cabin fills the right third (x 626-950). The players run across the yard and in
// through the front door on its left wall. Its walls have window gaps the enemies can shoot
// through. A few trees and rocks in the yard give the enemies cover.
constexpr SDL_FRect cabinFloorRect{626.0f, 34.0f, 324.0f, 572.0f};
constexpr float cabinLeft = 626.0f;

void AddWall(AppContext* app, float x, float y, float w, float h, bool window = false) {
    app->walls.push_back({{x, y, w, h}, window});
}

void BuildCabinLevel(AppContext* app) {
    app->obstacles.clear();
    // The yard (kept clear of the path to the door, y ~280-370, and the joystick corner)
    AddObstacle(app, ObstacleType::Cedar, 140.0f, 170.0f);
    AddObstacle(app, ObstacleType::RockLarge, 300.0f, 150.0f);
    AddObstacle(app, ObstacleType::Fir, 470.0f, 110.0f);
    AddObstacle(app, ObstacleType::RockSmall, 330.0f, 480.0f);
    AddObstacle(app, ObstacleType::Larch, 500.0f, 470.0f);

    constexpr float t = 14.0f; // wall thickness
    constexpr float right = cabinLeft + 324.0f;
    // Top wall, with one window
    AddWall(app, cabinLeft, 34.0f, 94.0f, t);
    AddWall(app, 720.0f, 34.0f, 70.0f, t, true);
    AddWall(app, 790.0f, 34.0f, right - 790.0f, t);
    // Bottom wall, with one window
    AddWall(app, cabinLeft, 592.0f, 124.0f, t);
    AddWall(app, 750.0f, 592.0f, 70.0f, t, true);
    AddWall(app, 820.0f, 592.0f, right - 820.0f, t);
    // Back (right) wall
    AddWall(app, right - t, 34.0f, t, 572.0f);
    // Front (left) wall, facing the yard: window, doorway, window
    AddWall(app, cabinLeft, 34.0f, t, 96.0f);
    AddWall(app, cabinLeft, 130.0f, t, 60.0f, true);
    AddWall(app, cabinLeft, 190.0f, t, 70.0f);
    // (front door from y 260 to 380)
    AddWall(app, cabinLeft, 380.0f, t, 70.0f);
    AddWall(app, cabinLeft, 450.0f, t, 60.0f, true);
    AddWall(app, cabinLeft, 510.0f, t, 96.0f);
}

void BuildLevel(AppContext* app, int stage) {
    app->walls.clear();
    if (stage == 0) BuildKaniksuLevel(app);
    else if (stage == 1) BuildSparseForestLevel(app);
    else BuildCabinLevel(app);
}

// If a circle overlaps a standing tree/rock, push it out. Returns true if it touched one.
bool PushOutOfObstacles(const AppContext* app, Vector2& position, float radius, Vector2* pushNormal = nullptr) {
    bool touched = false;
    for (const Obstacle& obstacle : app->obstacles) {
        if (!obstacle.IsStanding()) continue;
        const float minDistance = radius + InfoFor(obstacle.type).radius;
        Vector2 offset{position.x - obstacle.position.x, position.y - obstacle.position.y};
        const float distance = Length(offset);
        if (distance < minDistance) {
            const Vector2 normal = distance > 0.001f ? Vector2{offset.x / distance, offset.y / distance} : Vector2{1.0f, 0.0f};
            position.x = obstacle.position.x + normal.x * minDistance;
            position.y = obstacle.position.y + normal.y * minDistance;
            if (pushNormal) *pushNormal = normal;
            touched = true;
        }
    }
    return touched;
}

bool OverlapsObstacle(const AppContext* app, Vector2 position, float radius) {
    for (const Obstacle& obstacle : app->obstacles) {
        if (obstacle.IsStanding() && Distance(position, obstacle.position) < radius + InfoFor(obstacle.type).radius) {
            return true;
        }
    }
    return false;
}

// Push a circle out of any cabin wall or window it overlaps. Returns true if it touched one.
bool PushOutOfWalls(const AppContext* app, Vector2& position, float radius, Vector2* pushNormal = nullptr) {
    bool touched = false;
    for (const Wall& wall : app->walls) {
        const SDL_FRect& r = wall.rect;
        const Vector2 closest{std::clamp(position.x, r.x, r.x + r.w), std::clamp(position.y, r.y, r.y + r.h)};
        const Vector2 offset{position.x - closest.x, position.y - closest.y};
        const float distance = Length(offset);
        if (distance >= radius) continue;
        Vector2 normal;
        if (distance > 0.001f) {
            normal = {offset.x / distance, offset.y / distance};
            position = {closest.x + normal.x * radius, closest.y + normal.y * radius};
        } else {
            // Centre is inside the wall: push out through the nearest side.
            const float left = position.x - r.x, right = r.x + r.w - position.x;
            const float upSide = position.y - r.y, downSide = r.y + r.h - position.y;
            const float best = std::min({left, right, upSide, downSide});
            if (best == left) { normal = {-1.0f, 0.0f}; position.x = r.x - radius; }
            else if (best == right) { normal = {1.0f, 0.0f}; position.x = r.x + r.w + radius; }
            else if (best == upSide) { normal = {0.0f, -1.0f}; position.y = r.y - radius; }
            else { normal = {0.0f, 1.0f}; position.y = r.y + r.h + radius; }
        }
        if (pushNormal) *pushNormal = normal;
        touched = true;
    }
    return touched;
}

// Solid walls stop bullets; windows don't.
bool BulletHitsWall(const AppContext* app, Vector2 position) {
    for (const Wall& wall : app->walls) {
        if (wall.window) continue;
        const SDL_FRect& r = wall.rect;
        if (position.x >= r.x - 3.0f && position.x <= r.x + r.w + 3.0f
            && position.y >= r.y - 3.0f && position.y <= r.y + r.h + 3.0f) {
            return true;
        }
    }
    return false;
}

void SpawnEnemy(AppContext* app) {
    Vector2 position;
    const bool cabin = stageInfo[app->stage].cabin;
    const float maxX = cabin ? cabinLeft - 90.0f : screenWidth - enemyRadius; // cabin stage: enemies come from the yard
    for (int attempt = 0; attempt < 12; ++attempt) { // find an edge spot that isn't inside a tree/rock
        int side = std::uniform_int_distribution<int>(0, 3)(app->randomEngine);
        if (cabin && side == 1) side = 0;
        if (side == 0) position = {enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
        if (side == 1) position = {screenWidth - enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
        if (side == 2) position = {RandomFloat(app, enemyRadius, maxX), enemyRadius};
        if (side == 3) position = {RandomFloat(app, enemyRadius, maxX), screenHeight - enemyRadius};
        if (!OverlapsObstacle(app, position, enemyRadius + 4.0f)) break;
    }

    const float angle = RandomFloat(app, 0.0f, 6.2831853f);
    Enemy enemy;
    enemy.position = position;
    enemy.direction = {std::cos(angle), std::sin(angle)};
    enemy.speed = RandomFloat(app, 45.0f, 95.0f);
    enemy.timeToTurn = RandomFloat(app, 0.5f, 1.8f);
    enemy.shootTimer = RandomFloat(app, enemyShootMinDelay, enemyShootMaxDelay);
    app->enemies.push_back(enemy);
}

// Stage 3: a wave lines up along the left edge and sets off towards the cabin together.
void SpawnMarchingWave(AppContext* app, int count, int hp) {
    constexpr float top = 70.0f, bottom = screenHeight - 70.0f;
    for (int i = 0; i < count; ++i) {
        Enemy enemy;
        const float lane = top + (bottom - top) * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        enemy.position = {enemyRadius + RandomFloat(app, 0.0f, 24.0f), lane + RandomFloat(app, -18.0f, 18.0f)};
        if (OverlapsObstacle(app, enemy.position, enemyRadius + 4.0f)) enemy.position.y += 45.0f;
        enemy.direction = {1.0f, 0.0f};
        enemy.speed = RandomFloat(app, marchSpeedMin, marchSpeedMax);
        enemy.shootTimer = RandomFloat(app, enemyShootMinDelay, enemyShootMaxDelay);
        enemy.wobblePhase = RandomFloat(app, 0.0f, 6.2831853f);
        enemy.hp = enemy.maxHp = hp;
        app->enemies.push_back(enemy);
    }
}

void TrySpawnEnemyDrop(AppContext* app, Vector2 position) {
    const int roll = std::uniform_int_distribution<int>(1, 100)(app->randomEngine);
    PowerUpType type = PowerUpType::none;
    if (roll <= 15) type = PowerUpType::health;
    else if (roll <= 20) type = PowerUpType::shotgun;
    else if (roll <= 25) type = PowerUpType::uzi;
    if (type != PowerUpType::none) app->pickups.push_back({position, type});
}

// ============================================================================
// Combat
// ============================================================================
void DamagePlayer(AppContext* app, size_t index) {
    PlayerStatus& status = app->players[index];
    if (!status.IsAlive() || status.invulnerable > 0.0f) return;
    status.hp -= 1;
    status.invulnerable = playerInvulnerableTime;
    PlaySound(app, Sound::PlayerHit);
    if (status.hp <= 0) {
        status.hp = 0;
        status.respawn = playerRespawnTime;
    }
}

// Where each player is, and whether they can currently be hit. Index 0 host, 1 guest.
bool PlayerTarget(const AppContext* app, size_t index, Vector2& position) {
    if (!app->players[index].IsAlive()) return false;
    if (index == ownerHostPlayer) {
        position = app->player;
        return true;
    }
    if (usb::isConnected() && app->lastRemoteTime != 0 && SDL_GetTicks() - app->lastRemoteTime < 1000) {
        position = app->remotePlayer;
        return true;
    }
    return false;
}

void CollectPickups(AppContext* app) {
    for (auto pickup = app->pickups.begin(); pickup != app->pickups.end();) {
        bool collected = false;
        for (size_t owner = 0; owner < app->players.size(); ++owner) {
            Vector2 playerPosition;
            if (!PlayerTarget(app, owner, playerPosition)
                || Distance(pickup->position, playerPosition) > playerHitRadius + 14.0f) continue;

            PlayerStatus& status = app->players[owner];
            if (pickup->type == PowerUpType::health) {
                status.hp = playerMaxHp;
                status.respawn = 0.0f;
                collected = true;
            } else if (status.heldPowerUp == PowerUpType::none) {
                status.heldPowerUp = pickup->type;
                collected = true;
            }
            if (collected) break;
        }
        if (collected) pickup = app->pickups.erase(pickup);
        else ++pickup;
    }
}

void UpdateActivePowerUps(AppContext* app, float deltaTime) {
    for (size_t owner = 0; owner < app->players.size(); ++owner) {
        PlayerStatus& status = app->players[owner];
        if (status.activePowerUp == PowerUpType::none) continue;

        status.activePowerUpTimer = std::max(0.0f, status.activePowerUpTimer - deltaTime);
        if (status.activePowerUpTimer <= 0.0f) {
            status.activePowerUp = PowerUpType::none;
            status.uziFireTimer = 0.0f;
            continue;
        }
        if (status.activePowerUp != PowerUpType::uzi) continue;

        Vector2 position;
        if (!PlayerTarget(app, owner, position)) continue;
        constexpr float tau = 6.2831853f;
        status.uziAngle = std::fmod(status.uziAngle + uziRotationSpeed * deltaTime, tau);
        status.uziFireTimer -= deltaTime;
        while (status.uziFireTimer <= 0.0f && status.activePowerUpTimer > 0.0f) {
            PlaySound(app, Sound::Uzi); // one sound per 3-bullet burst
            for (int bullet = 0; bullet < uziBulletsPerBurst; ++bullet) {
                const float offset = (static_cast<float>(bullet) - (uziBulletsPerBurst - 1) * 0.5f)
                                   * uziFanRadians;
                const float angle = status.uziAngle + offset;
                FireBullet(app, position, {std::cos(angle), std::sin(angle)},
                           static_cast<uint8_t>(owner));
            }
            status.uziFireTimer += uziBurstInterval;
        }
    }
}

void EnemyShoot(AppContext* app, const Enemy& enemy) {
    // Aim at the nearest living player in range.
    Vector2 best{};
    float bestDistance = enemyShootRange;
    bool found = false;
    for (size_t i = 0; i < app->players.size(); ++i) {
        Vector2 target;
        if (PlayerTarget(app, i, target) && Distance(enemy.position, target) < bestDistance) {
            best = target;
            bestDistance = Distance(enemy.position, target);
            found = true;
        }
    }
    if (!found) return;
    const Vector2 direction = Normalized({best.x - enemy.position.x, best.y - enemy.position.y});
    Bullet bullet;
    bullet.position = {enemy.position.x + direction.x * (enemyRadius + 6.0f),
                       enemy.position.y + direction.y * (enemyRadius + 6.0f)};
    bullet.direction = direction;
    bullet.owner = ownerEnemy;
    bullet.speed = enemyBulletSpeed;
    app->bullets.push_back(bullet);
}

// ============================================================================
// Game flow
// ============================================================================
Vector2 StartPosition(int stage, uint8_t owner) {
    return owner == ownerHostPlayer ? stageInfo[stage].hostStart : stageInfo[stage].guestStart;
}

// Build a stage and put everyone at the start. Runs on both phones (the guest when the host's
// snapshot says the stage changed), so each phone places its own player.
void SetupStage(AppContext* app, int stage) {
    app->stage = std::clamp(stage, 0, stageCount - 1);
    BuildLevel(app, app->stage);
    app->enemies.clear();
    app->bullets.clear();
    app->pickups.clear();
    app->enemiesSpawned = 0;
    app->enemiesLeft = stageInfo[app->stage].totalEnemies;
    app->waveTimer = 0.0f;
    // Restore full health/ammo for the new stage while keeping each player's kill count for this run.
    const std::array<int, 2> savedKills{app->players[0].kills, app->players[1].kills};
    app->players = {};
    ResetAmmoForSelectedSkins(app);
    for (size_t i = 0; i < app->players.size(); ++i) {
        app->players[i].kills = savedKills[i];
    }
    app->player = {entryX, StartPosition(app->stage, MyOwnerId()).y}; // they run in during the intro
    app->aimDirection = {1.0f, 0.0f};
    app->phase = GamePhase::Playing;
    app->phaseTimer = 0.0f;
    app->noAmmoTimer = 0.0f;
    app->shotgunCooldown = 0.0f;
}

void StartGame(AppContext* app) {
    app->players = {};
    app->scoreRecorded = false;
    app->runTime = 0.0f;
    SetupStage(app, 0);
}

// Waves, stage clear, the run to the next stage, victory. Only the phone in charge runs this.
void UpdateGameFlow(AppContext* app, float deltaTime) {
    app->phaseTimer += deltaTime;
    if (app->phase == GamePhase::Playing || app->phase == GamePhase::Transition) {
        app->runTime += deltaTime; // the clock runs from START until victory / game over
    }
    if (app->phase == GamePhase::Playing) {
        const StageInfo& info = stageInfo[app->stage];
        app->enemiesLeft = info.totalEnemies - app->enemiesSpawned + static_cast<int>(app->enemies.size());

        // Everyone playing is down at the same time: game over.
        // (One player down just waits to respawn; with no second phone, player 2 isn't playing.)
        const bool hostDown = !app->players[ownerHostPlayer].IsAlive();
        const bool guestDown = !HasRemotePlayer(app) || !app->players[ownerGuestPlayer].IsAlive();
        if (hostDown && guestDown) {
            app->bullets.clear();
            app->phase = GamePhase::GameOver;
            app->phaseTimer = 0.0f;
            if (!app->scoreRecorded) { // a lost run still goes on the scoreboard, as DNF
                RecordScore(app, false);
                app->scoreRecorded = true;
            }
            return;
        }
        // Every stage: the next wave comes once this one is down.
        if (app->phaseTimer < info.introTime || !app->enemies.empty()) return;

        if (app->enemiesSpawned >= info.totalEnemies) {
            // Stage cleared: run to the next one, or win after the last.
            app->bullets.clear();
            app->phase = app->stage + 1 < stageCount ? GamePhase::Transition : GamePhase::Victory;
            app->phaseTimer = 0.0f;
            if (app->phase == GamePhase::Victory && !app->scoreRecorded) {
                RecordScore(app, true);
                app->scoreRecorded = true;
            }
            return;
        }
        // Everyone in this wave is down: next wave after a short breather.
        app->waveTimer -= deltaTime;
        if (app->waveTimer <= 0.0f) {
            const int count = std::min(info.waveSize, info.totalEnemies - app->enemiesSpawned);
            if (info.cabin) {
                const bool finalWave = app->enemiesSpawned + count >= info.totalEnemies;
                SpawnMarchingWave(app, count, finalWave ? finalWaveEnemyHp : enemyMaxHp);
            } else {
                for (int i = 0; i < count; ++i) SpawnEnemy(app);
            }
            app->enemiesSpawned += count;
            app->waveTimer = waveDelay;
        }
    } else if (app->phase == GamePhase::Transition && app->phaseTimer >= transitionTime) {
        SetupStage(app, app->stage + 1);
    }
}

bool InsideRect(float x, float y, const SDL_FRect& r) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

// ---- Title screen name picker: three letters under your character, an arrow above and below each.
constexpr float nameLetterY = 296.0f;
constexpr float nameLetterGap = 34.0f;

// Where a player's preview + name sit on the title screen (left column).
float PreviewCenterX(const AppContext* app, uint8_t owner) {
    if (!HasRemotePlayer(app)) return 240.0f;
    return owner == ownerHostPlayer ? 150.0f : 330.0f;
}

float NameLetterX(const AppContext* app, int index) {
    return PreviewCenterX(app, MyOwnerId()) + static_cast<float>(index - 1) * nameLetterGap;
}

// Tap area for the arrow above (up = true) or below a letter.
SDL_FRect NameArrowRect(const AppContext* app, int index, bool up) {
    const float x = NameLetterX(app, index);
    return up ? SDL_FRect{x - 16.0f, nameLetterY - 32.0f, 32.0f, 28.0f}
              : SDL_FRect{x - 16.0f, nameLetterY + 24.0f, 32.0f, 28.0f};
}

// A tap on the title or victory screen.
void HandleMenuTap(AppContext* app, float x, float y) {
    // Both phones can set their own name on the title screen.
    if (app->phase == GamePhase::Title) {
        for (int i = 0; i < nameLength; ++i) {
            if (InsideRect(x, y, NameArrowRect(app, i, true))) { StepNameLetter(app, i, +1); return; }
            if (InsideRect(x, y, NameArrowRect(app, i, false))) { StepNameLetter(app, i, -1); return; }
        }
    }
    if (!IsInCharge()) return; // the guest waits for the host
    if (InsideRect(x, y, StartButtonForPhase(app->phase))) {
        if (app->phase == GamePhase::Title) StartGame(app);
        else { app->phase = GamePhase::Title; app->phaseTimer = 0.0f; } // victory / game over -> title
    } else if (app->phase == GamePhase::Title && InsideRect(x, y, swapSkinsButton)) {
        app->hostSkin ^= 1;
        ResetAmmoForSelectedSkins(app);
    }
}
} // namespace

SDL_AppResult SDL_AppInit(void** appstate, int, char**) {
    // Touch controls have their own multi-finger events; avoid duplicate mouse events.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    // Phones: always landscape, so the joystick and shoot button stay where players expect.
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }

    auto* app = new AppContext{};
    ResetAmmoForSelectedSkins(app);

#ifdef __ANDROID__
    // Phones: true fullscreen, which hides the status bar that was covering the top of the game.
    const SDL_WindowFlags windowFlags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#else
    const SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    app->window = SDL_CreateWindow("Ruby Ridge", screenWidth, screenHeight, windowFlags);
    if (!app->window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        delete app;
        SDL_Quit();
        return SDL_APP_FAILURE;
    }

    app->renderer = SDL_CreateRenderer(app->window, nullptr);
    if (!app->renderer) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        SDL_DestroyWindow(app->window);
        delete app;
        SDL_Quit();
        return SDL_APP_FAILURE;
    }

    SDL_SetRenderLogicalPresentation(app->renderer, screenWidth, screenHeight,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderDrawBlendMode(app->renderer, SDL_BLENDMODE_BLEND); // allows see-through health bars etc.
    app->rifleTexture = LoadWeaponTexture(app->renderer, "weapons/rifle.png");
    app->shotgunTexture = LoadWeaponTexture(app->renderer, "weapons/shotgun.png");
    app->pistolTexture = LoadWeaponTexture(app->renderer, "weapons/pistol.png");
    app->uziTexture = LoadWeaponTexture(app->renderer, "weapons/uzi.png");

    // Kaniksu National Forest art (all stages), plus the cabin floor/walls for stage 3.
    // The game opens on the title screen, with the stage 1 forest behind it.
    LoadSceneArt(app, "kaniksu");
    BuildLevel(app, 0);
    LoadLeaderboard(app);

    // If sprites can't be loaded, the game keeps going and draws plain shapes instead.
    if (!LoadSpriteFrames(app, app->playerFrames, "player")) {
        SDL_Log("Player sprites could not be loaded");
        DestroySpriteFrames(app->playerFrames);
    }
    if (!LoadSpriteFrames(app, app->enemyFrames, "enemy")) {
        SDL_Log("Enemy sprites could not be loaded");
        DestroySpriteFrames(app->enemyFrames);
    }
    if (!LoadSpriteFrames(app, app->player2Frames, "player2")) {
        SDL_Log("Player 2 sprites could not be loaded");
        DestroySpriteFrames(app->player2Frames);
    }
    int gamepadCount = 0;
    SDL_JoystickID* gamepads = SDL_GetGamepads(&gamepadCount);
    if (gamepads && gamepadCount > 0) {
        app->gamepad = SDL_OpenGamepad(gamepads[0]);
    }
    SDL_free(gamepads);

    StartAudio(app); // the title song starts on the first frame (UpdateMusic)

    app->previousFrameTime = SDL_GetTicks();
    SDL_ShowWindow(app->window);
    *appstate = app;
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    auto* app = static_cast<AppContext*>(appstate);

    // Convert mouse and touch positions into our 960x640 game coordinates.
    // This accounts for the black bars SDL adds on screens with a different shape (e.g. wide phones).
    SDL_ConvertEventToRenderCoordinates(app->renderer, event);

    // Title and victory screens: taps/clicks press the menu buttons.
    if (IsMenuPhase(app->phase)) {
        const SDL_FRect activeButton = StartButtonForPhase(app->phase);
        if (event->type == SDL_EVENT_FINGER_DOWN) HandleMenuTap(app, event->tfinger.x, event->tfinger.y);
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
            HandleMenuTap(app, event->button.x, event->button.y);
        }
        if (event->type == SDL_EVENT_KEY_DOWN) {
            if (event->key.key == SDLK_ESCAPE) return SDL_APP_SUCCESS;
            if (!event->key.repeat && (event->key.key == SDLK_RETURN || event->key.key == SDLK_SPACE)) {
                HandleMenuTap(app, activeButton.x + 1.0f, activeButton.y + 1.0f);
            }
        }
        if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && event->gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
            HandleMenuTap(app, activeButton.x + 1.0f, activeButton.y + 1.0f);
        }
        if (event->type == SDL_EVENT_GAMEPAD_ADDED && !app->gamepad) {
            app->gamepad = SDL_OpenGamepad(event->gdevice.which);
        }
        if (event->type == SDL_EVENT_GAMEPAD_REMOVED && app->gamepad
            && SDL_GetGamepadID(app->gamepad) == event->gdevice.which) {
            SDL_CloseGamepad(app->gamepad);
            app->gamepad = nullptr;
            app->gamepadShootWasDown = false;
        }
        if (event->type == SDL_EVENT_QUIT) return SDL_APP_SUCCESS;
        return SDL_APP_CONTINUE;
    }

    switch (event->type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;

    case SDL_EVENT_KEY_DOWN:
        if (event->key.key == SDLK_ESCAPE) {
            return SDL_APP_SUCCESS;
        }
        if (!event->key.repeat && event->key.key == SDLK_E) {
            RequestPowerUpUse(app);
        }
        if (!event->key.repeat && event->key.key == SDLK_SPACE) {
            app->shootHeld = true;
        }
        break;

    case SDL_EVENT_KEY_UP:
        if (event->key.key == SDLK_SPACE) {
            app->shootHeld = false;
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_LEFT) {
            const float x = event->button.x;
            const float y = event->button.y;
            if (InsideRect(x, y, powerUpButton)) {
                RequestPowerUpUse(app);
            } else if (IsInsideCircle(x, y, StickCenter(), stickRadius + 20.0f)) {
                app->draggingStick = true;
                UpdateStick(app, x, y);
            } else if (IsInsideCircle(x, y, AimStickCenter(), stickRadius + 20.0f)
                       && !app->draggingAimStick) {
                app->draggingAimStick = true;
                app->aimTapCandidate = IsInsideCircle(x, y, AimStickCenter(), aimTapRadius);
                UpdateAimStick(app, x, y);
            }
        }
        break;

    case SDL_EVENT_MOUSE_MOTION:
        if (app->draggingStick) {
            UpdateStick(app, event->motion.x, event->motion.y);
        }
        if (app->draggingAimStick) {
            UpdateAimStick(app, event->motion.x, event->motion.y);
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == SDL_BUTTON_LEFT) {
            app->draggingStick = false;
            app->stickInput = {};
            if (app->draggingAimStick) {
                app->draggingAimStick = false;
                app->aimStickInput = {};
                if (app->aimTapCandidate && AimAtNearestEnemy(app)) {
                    app->shootRequested = true;
                }
                app->aimTapCandidate = false;
            }
        }
        break;

    case SDL_EVENT_FINGER_DOWN: {
        const float x = event->tfinger.x; // already in game coordinates (converted above)
        const float y = event->tfinger.y;
        if (InsideRect(x, y, powerUpButton)) {
            RequestPowerUpUse(app);
        } else if (IsInsideCircle(x, y, StickCenter(), stickRadius + 24.0f) && !app->hasStickFinger) {
            app->hasStickFinger = true;
            app->stickFinger = event->tfinger.fingerID;
            app->draggingStick = true;
            UpdateStick(app, x, y);
        } else if (IsInsideCircle(x, y, AimStickCenter(), stickRadius + 20.0f)
                   && !app->hasAimFinger) {
            app->hasAimFinger = true;
            app->aimFinger = event->tfinger.fingerID;
            app->aimTapCandidate = IsInsideCircle(x, y, AimStickCenter(), aimTapRadius);
            UpdateAimStick(app, x, y);
            app->draggingAimStick = true;
        }
        break;
    }

    case SDL_EVENT_FINGER_MOTION:
        if (app->hasStickFinger && event->tfinger.fingerID == app->stickFinger) {
            UpdateStick(app, event->tfinger.x, event->tfinger.y);
        }
        if (app->hasAimFinger && event->tfinger.fingerID == app->aimFinger) {
            UpdateAimStick(app, event->tfinger.x, event->tfinger.y);
        }
        break;

    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        if (app->hasStickFinger && event->tfinger.fingerID == app->stickFinger) {
            app->hasStickFinger = false;
            app->draggingStick = false;
            app->stickInput = {};
        }
        if (app->hasAimFinger && event->tfinger.fingerID == app->aimFinger) {
            const bool tappedCenter = app->aimTapCandidate;
            app->hasAimFinger = false;
            app->draggingAimStick = false;
            app->aimStickInput = {};
            app->aimTapCandidate = false;
            if (event->type == SDL_EVENT_FINGER_UP && tappedCenter && AimAtNearestEnemy(app)) {
                app->shootRequested = true;
            }
        }
        break;

    case SDL_EVENT_GAMEPAD_ADDED:
        if (!app->gamepad) {
            app->gamepad = SDL_OpenGamepad(event->gdevice.which);
        }
        break;

    case SDL_EVENT_GAMEPAD_REMOVED:
        if (app->gamepad && SDL_GetGamepadID(app->gamepad) == event->gdevice.which) {
            SDL_CloseGamepad(app->gamepad);
            app->gamepad = nullptr;
            app->gamepadShootWasDown = false;
        }
        break;

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (event->gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
            app->shootHeld = true;
        }
        break;

    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (event->gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
            app->shootHeld = false;
        }
        break;
    }

    return SDL_APP_CONTINUE;
}

// Stages 1-2: enemies wander about, bouncing off the edges, trees and rocks.
void WanderEnemy(AppContext* app, Enemy& enemy, float deltaTime) {
    enemy.timeToTurn -= deltaTime;
    if (enemy.timeToTurn <= 0.0f) {
        const float angle = RandomFloat(app, -1.4f, 1.4f);
        const float cosine = std::cos(angle);
        const float sine = std::sin(angle);
        enemy.direction = Normalized({enemy.direction.x * cosine - enemy.direction.y * sine,
                                      enemy.direction.x * sine + enemy.direction.y * cosine});
        enemy.timeToTurn = RandomFloat(app, 0.5f, 1.8f);
    }
    enemy.position.x += enemy.direction.x * enemy.speed * deltaTime;
    enemy.position.y += enemy.direction.y * enemy.speed * deltaTime;
    if (enemy.position.x < enemyRadius || enemy.position.x > screenWidth - enemyRadius) {
        enemy.direction.x *= -1.0f;
        enemy.position.x = std::clamp(enemy.position.x, enemyRadius, screenWidth - enemyRadius);
    }
    if (enemy.position.y < enemyRadius || enemy.position.y > screenHeight - enemyRadius) {
        enemy.direction.y *= -1.0f;
        enemy.position.y = std::clamp(enemy.position.y, enemyRadius, screenHeight - enemyRadius);
    }
    Vector2 normal;
    if (PushOutOfObstacles(app, enemy.position, enemyRadius, &normal)
        || PushOutOfWalls(app, enemy.position, enemyRadius, &normal)) {
        enemy.direction = normal; // walk away from the tree/rock/wall it bumped into
    }
}

// Stage 3: a slow, steady march from the left edge towards the cabin. Across the yard they walk
// mostly rightwards, drifting into line with the front door as they get closer; at the door they
// squeeze through; inside they go for the nearest player. Trees, rocks and walls are stepped round.
void MarchTowardCabin(AppContext* app, Enemy& enemy, float deltaTime) {
    Vector2 direction{};
    float speed = enemy.speed;
    if (enemy.sidestep > 0.0f) {
        enemy.sidestep -= deltaTime;
        direction = enemy.sidestepDirection;
    } else if (enemy.position.x < cabinLeft - 30.0f) {
        const float distanceToWall = std::max(cabinLeft - enemy.position.x, 60.0f);
        const float sway = 0.35f * std::sin(app->phaseTimer * 1.6f + enemy.wobblePhase);
        const float towardsDoor = std::clamp((cabinDoorY - enemy.position.y) / distanceToWall * 1.6f, -1.2f, 1.2f);
        direction = Normalized({1.0f, towardsDoor + sway});
    } else if (enemy.position.x < cabinLeft + 40.0f) {
        direction = Normalized({1.0f, std::clamp((cabinDoorY - enemy.position.y) / 30.0f, -1.5f, 1.5f)});
    } else {
        // Inside the cabin: nearest living player.
        float bestDistance = std::numeric_limits<float>::max();
        for (size_t i = 0; i < app->players.size(); ++i) {
            Vector2 target;
            if (PlayerTarget(app, i, target) && Distance(enemy.position, target) < bestDistance) {
                bestDistance = Distance(enemy.position, target);
                direction = Normalized({target.x - enemy.position.x, target.y - enemy.position.y});
            }
        }
        if (bestDistance < enemyRadius + playerHitRadius - 2.0f) direction = {}; // close enough
        speed *= 1.3f;
    }

    enemy.position.x += direction.x * speed * deltaTime;
    enemy.position.y += direction.y * speed * deltaTime;
    enemy.position.x = std::clamp(enemy.position.x, enemyRadius, screenWidth - enemyRadius);
    enemy.position.y = std::clamp(enemy.position.y, enemyRadius, screenHeight - enemyRadius);

    Vector2 normal;
    if ((PushOutOfObstacles(app, enemy.position, enemyRadius, &normal)
         || PushOutOfWalls(app, enemy.position, enemyRadius, &normal))
        && enemy.sidestep <= 0.0f) {
        // Bumped into something: step sideways round it, on the side nearer the door.
        Vector2 tangent{-normal.y, normal.x};
        const float wantY = cabinDoorY - enemy.position.y;
        if (tangent.y * wantY < 0.0f || (std::abs(wantY) < 1.0f && tangent.x < 0.0f)) tangent = {-tangent.x, -tangent.y};
        enemy.sidestepDirection = Normalized({tangent.x + normal.x * 0.3f, tangent.y + normal.y * 0.3f});
        enemy.sidestep = 0.4f;
    }
    if (Length(direction) > 0.0f) enemy.direction = direction; // facing for the walk animation
}

// Move enemies and bullets and work out hits. Only the phone in charge calls this.
void UpdateWorld(AppContext* app, float deltaTime) {
    // ---- Players: invulnerability and respawning ----
    for (size_t i = 0; i < app->players.size(); ++i) {
        PlayerStatus& status = app->players[i];
        status.invulnerable = std::max(0.0f, status.invulnerable - deltaTime);
        UpdateAmmo(status, AmmoCapacityForOwner(app, static_cast<uint8_t>(i)), deltaTime);
        if (!status.IsAlive()) {
            status.respawn -= deltaTime;
            if (status.respawn <= 0.0f) {
                status.hp = playerMaxHp;
                status.respawn = 0.0f;
                status.invulnerable = 2.0f; // a moment of safety after coming back
            }
        }
    }
    UpdateActivePowerUps(app, deltaTime);

    // ---- Enemies: wander, bounce off trees/rocks/cabin walls, shoot ----
    const bool marchStage = stageInfo[app->stage].cabin;
    for (Enemy& enemy : app->enemies) {
        if (marchStage) MarchTowardCabin(app, enemy, deltaTime);
        else WanderEnemy(app, enemy, deltaTime);

        enemy.shootTimer -= deltaTime;
        if (enemy.shootTimer <= 0.0f) {
            EnemyShoot(app, enemy);
            enemy.shootTimer = RandomFloat(app, enemyShootMinDelay, enemyShootMaxDelay);
        }

        // Touching an enemy hurts.
        for (size_t i = 0; i < app->players.size(); ++i) {
            Vector2 target;
            if (PlayerTarget(app, i, target) && Distance(enemy.position, target) < enemyRadius + playerHitRadius) {
                DamagePlayer(app, i);
            }
        }
    }

    // ---- Bullets: move, then hit trees/rocks, enemies or players ----
    for (Bullet& bullet : app->bullets) {
        bullet.position.x += bullet.direction.x * bullet.speed * deltaTime;
        bullet.position.y += bullet.direction.y * bullet.speed * deltaTime;
    }

    std::vector<bool> bulletGone(app->bullets.size(), false);
    for (size_t b = 0; b < app->bullets.size(); ++b) {
        const Bullet& bullet = app->bullets[b];

        // Trees and rocks stop every bullet (cover!) and take 1 damage.
        for (Obstacle& obstacle : app->obstacles) {
            if (obstacle.IsStanding() && Distance(bullet.position, obstacle.position) < InfoFor(obstacle.type).radius + 4.0f) {
                obstacle.hp -= bullet.damage;
                obstacle.hitFlash = hitFlashTime;
                bulletGone[b] = true;
                break;
            }
        }
        if (bulletGone[b]) continue;

        // Cabin walls stop bullets; windows let them through.
        if (BulletHitsWall(app, bullet.position)) {
            bulletGone[b] = true;
            continue;
        }

        if (bullet.owner == ownerEnemy) {
            // Enemy bullets hurt players.
            for (size_t i = 0; i < app->players.size(); ++i) {
                Vector2 target;
                if (PlayerTarget(app, i, target) && Distance(bullet.position, target) < playerHitRadius + 4.0f) {
                    DamagePlayer(app, i);
                    bulletGone[b] = true;
                    break;
                }
            }
        } else {
            // Player bullets hurt enemies (no friendly fire).
            for (Enemy& enemy : app->enemies) {
                if (enemy.hp > 0 && Distance(bullet.position, enemy.position) < enemyRadius + 5.0f) {
                    enemy.hp -= bullet.damage;
                    enemy.hitFlash = hitFlashTime;
                    PlaySound(app, Sound::EnemyHit);
                    if (enemy.hp <= 0) TrySpawnEnemyDrop(app, enemy.position);
                    if (enemy.hp <= 0 && bullet.owner < app->players.size()) {
                        app->players[bullet.owner].kills += 1;
                    }
                    bulletGone[b] = true;
                    break;
                }
            }
        }

        if (bullet.position.x < -12.0f || bullet.position.x > screenWidth + 12.0f
            || bullet.position.y < -12.0f || bullet.position.y > screenHeight + 12.0f) {
            bulletGone[b] = true;
        }
    }
    size_t index = 0;
    std::erase_if(app->bullets, [&](const Bullet&) { return bulletGone[index++]; });
    std::erase_if(app->enemies, [](const Enemy& enemy) { return enemy.hp <= 0; });
    CollectPickups(app);
}

// Hit flashes fade on every phone (the guest gets them from snapshots).
void UpdateEffects(AppContext* app, float deltaTime) {
    for (Obstacle& obstacle : app->obstacles) obstacle.hitFlash = std::max(0.0f, obstacle.hitFlash - deltaTime);
    for (Enemy& enemy : app->enemies) enemy.hitFlash = std::max(0.0f, enemy.hitFlash - deltaTime);
}

// ============================================================================
// Drawing
// ============================================================================
void DrawTextureCentered(SDL_Renderer* renderer, SDL_Texture* texture, Vector2 center) {
    float w = 0.0f, h = 0.0f;
    SDL_GetTextureSize(texture, &w, &h);
    const SDL_FRect rect{center.x - w * 0.5f, center.y - h * 0.5f, w, h};
    SDL_RenderTexture(renderer, texture, nullptr, &rect);
}

void DrawWeapon(SDL_Renderer* renderer, SDL_Texture* texture, Vector2 player, Vector2 aim) {
    if (!texture) return;
    const Vector2 direction = Normalized(aim);
    if (Length(direction) <= 0.0001f) return;

    float sourceWidth = 0.0f, sourceHeight = 0.0f;
    SDL_GetTextureSize(texture, &sourceWidth, &sourceHeight);
    constexpr float weaponWidth = 58.0f;
    const float weaponHeight = weaponWidth * sourceHeight / std::max(sourceWidth, 1.0f);
    const Vector2 center{player.x + direction.x * 12.0f, player.y + direction.y * 12.0f};
    const SDL_FRect destination{center.x - weaponWidth * 0.5f, center.y - weaponHeight * 0.5f,
                                weaponWidth, weaponHeight};
    const SDL_FPoint rotationCenter{weaponWidth * 0.5f, weaponHeight * 0.5f};
    const double angle = std::atan2(direction.y, direction.x) * 180.0 / 3.14159265358979323846;
    SDL_RenderTextureRotated(renderer, texture, nullptr, &destination, angle, &rotationCenter, SDL_FLIP_NONE);
}

// Draw a picture as large as fits in maxWidth x maxHeight, centred, keeping its shape.
void DrawTextureFit(SDL_Renderer* renderer, SDL_Texture* texture, Vector2 center, float maxWidth, float maxHeight) {
    float w = 1.0f, h = 1.0f;
    SDL_GetTextureSize(texture, &w, &h);
    const float scale = std::min(maxWidth / std::max(w, 1.0f), maxHeight / std::max(h, 1.0f));
    const SDL_FRect rect{center.x - w * scale * 0.5f, center.y - h * scale * 0.5f, w * scale, h * scale};
    SDL_RenderTexture(renderer, texture, nullptr, &rect);
}

void DrawTriangle(SDL_Renderer* renderer, const SDL_FRect& box, bool pointsUp, SDL_FColor color) {
    const float midX = box.x + box.w * 0.5f;
    const float top = box.y + 6.0f, bottom = box.y + box.h - 6.0f;
    SDL_Vertex v[3]{};
    v[0].position = {midX, pointsUp ? top : bottom};
    v[1].position = {box.x + 5.0f, pointsUp ? bottom : top};
    v[2].position = {box.x + box.w - 5.0f, pointsUp ? bottom : top};
    for (SDL_Vertex& vertex : v) vertex.color = color;
    SDL_RenderGeometry(renderer, nullptr, v, 3, nullptr, 0);
}

void DrawTextAt(SDL_Renderer* renderer, float x, float y, const char* text, float scale) {
    SDL_SetRenderScale(renderer, scale, scale);
    SDL_RenderDebugText(renderer, x / scale, y / scale, text);
    SDL_SetRenderScale(renderer, 1.0f, 1.0f);
}

void DrawHealthBar(SDL_Renderer* renderer, Vector2 center, float width, float fraction, Uint8 r, Uint8 g, Uint8 b) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 160);
    DrawFilledRect(renderer, center.x - width * 0.5f - 1.0f, center.y - 1.0f, width + 2.0f, 6.0f);
    SDL_SetRenderDrawColor(renderer, r, g, b, 255);
    DrawFilledRect(renderer, center.x - width * 0.5f, center.y, width * std::clamp(fraction, 0.0f, 1.0f), 4.0f);
}

void DrawTextCentered(SDL_Renderer* renderer, float centerX, float y, const char* text) {
    const float width = static_cast<float>(std::strlen(text)) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    SDL_RenderDebugText(renderer, centerX - width * 0.5f, y, text);
}

// Big pixel text: the debug font scaled up.
void DrawBigText(SDL_Renderer* renderer, float centerX, float y, const char* text, float scale) {
    SDL_SetRenderScale(renderer, scale, scale);
    DrawTextCentered(renderer, centerX / scale, y / scale, text);
    SDL_SetRenderScale(renderer, 1.0f, 1.0f);
}

// Flashing while invulnerable after a hit.
bool BlinkVisible(const PlayerStatus& status) {
    return status.invulnerable <= 0.0f || (SDL_GetTicks() / 90) % 2 == 0;
}

void DrawHearts(SDL_Renderer* renderer, float rightX, float y, const PlayerStatus& status, Uint8 r, Uint8 g, Uint8 b) {
    constexpr float size = 14.0f, gap = 4.0f;
    for (int i = 0; i < playerMaxHp; ++i) {
        const float x = rightX - (playerMaxHp - i) * (size + gap);
        if (i < status.hp) SDL_SetRenderDrawColor(renderer, r, g, b, 255);
        else SDL_SetRenderDrawColor(renderer, 60, 60, 70, 200);
        DrawFilledRect(renderer, x, y, size, size);
    }
}

void DrawAmmoIndicator(SDL_Renderer* renderer, float centerX, float y, const PlayerStatus& status,
                       int capacity, Uint8 r, Uint8 g, Uint8 b) {
    char text[32];
    SDL_snprintf(text, sizeof(text), "AMMO %d/%d", status.ammo, capacity);
    SDL_SetRenderDrawColor(renderer, r, g, b, SDL_ALPHA_OPAQUE);
    DrawTextCentered(renderer, centerX, y, text);
}

const char* PowerUpLabel(PowerUpType type) {
    switch (type) {
    case PowerUpType::shotgun: return "SHOTGUN";
    case PowerUpType::uzi: return "UZI";
    default: return "";
    }
}

void DrawPowerUpButton(const AppContext* app, const PlayerStatus& status) {
    SDL_Renderer* renderer = app->renderer;
    if (status.heldPowerUp == PowerUpType::none) return;
    const bool waitingForActivePowerUp = status.activePowerUp != PowerUpType::none;
    SDL_Texture* texture = status.heldPowerUp == PowerUpType::shotgun ? app->shotgunTexture : app->uziTexture;
    const Vector2 center{powerUpButton.x + powerUpButton.w * 0.5f, powerUpButton.y + powerUpButton.h * 0.5f};
    if (texture) {
        // The weapon itself is the button (greyed out while a power-up is already running).
        if (waitingForActivePowerUp) {
            SDL_SetTextureColorMod(texture, 110, 110, 110);
            SDL_SetTextureAlphaMod(texture, 150);
        }
        DrawTextureFit(renderer, texture, center, powerUpButton.w, powerUpButton.h);
        SDL_SetTextureColorMod(texture, 255, 255, 255);
        SDL_SetTextureAlphaMod(texture, 255);
        SDL_SetRenderDrawColor(renderer, 255, 230, 165, 255);
        DrawTextCentered(renderer, center.x, powerUpButton.y + powerUpButton.h + 4.0f,
                         waitingForActivePowerUp ? "POWER ACTIVE" : "TAP TO USE");
        return;
    }
    // No picture available: the old coloured box.
    if (waitingForActivePowerUp) SDL_SetRenderDrawColor(renderer, 74, 79, 86, 245);
    else if (status.heldPowerUp == PowerUpType::shotgun) SDL_SetRenderDrawColor(renderer, 174, 91, 44, 245);
    else SDL_SetRenderDrawColor(renderer, 42, 126, 150, 245);
    SDL_RenderFillRect(renderer, &powerUpButton);
    SDL_SetRenderDrawColor(renderer, 255, 230, 165, 255);
    SDL_RenderRect(renderer, &powerUpButton);
    char label[40];
    SDL_snprintf(label, sizeof(label), "%s %s", waitingForActivePowerUp ? "WAIT" : "USE",
                 PowerUpLabel(status.heldPowerUp));
    DrawTextCentered(renderer, center.x, powerUpButton.y + 20.0f, label);
    DrawTextCentered(renderer, center.x, powerUpButton.y + 36.0f,
                     waitingForActivePowerUp ? "POWER ACTIVE" : "TAP / E");
}

void DrawPickup(const AppContext* app, const Pickup& pickup) {
    SDL_Renderer* renderer = app->renderer;
    if (pickup.type == PowerUpType::health) {
        SDL_SetRenderDrawColor(renderer, 180, 45, 62, 255);
        DrawCircle(renderer, pickup.position, 16.0f);
        SDL_SetRenderDrawColor(renderer, 255, 240, 230, 255);
        DrawFilledRect(renderer, pickup.position.x - 3.0f, pickup.position.y - 9.0f, 6.0f, 18.0f);
        DrawFilledRect(renderer, pickup.position.x - 9.0f, pickup.position.y - 3.0f, 18.0f, 6.0f);
    } else {
        const bool shotgun = pickup.type == PowerUpType::shotgun;
        SDL_Texture* texture = shotgun ? app->shotgunTexture : app->uziTexture;
        if (texture) {
            // A soft pulsing glow under the weapon so it stands out on the grass.
            const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(SDL_GetTicks()) * 0.006f);
            if (shotgun) SDL_SetRenderDrawColor(renderer, 255, 170, 80, static_cast<Uint8>(50 + 50 * pulse));
            else SDL_SetRenderDrawColor(renderer, 90, 210, 240, static_cast<Uint8>(50 + 50 * pulse));
            DrawCircle(renderer, pickup.position, 20.0f + 3.0f * pulse);
            DrawTextureFit(renderer, texture, pickup.position, 48.0f, 30.0f);
            return;
        }
        if (shotgun) SDL_SetRenderDrawColor(renderer, 206, 127, 52, 255);
        else SDL_SetRenderDrawColor(renderer, 38, 151, 174, 255);
        DrawFilledRect(renderer, pickup.position.x - 19.0f, pickup.position.y - 13.0f, 38.0f, 26.0f);
        SDL_SetRenderDrawColor(renderer, 255, 250, 225, 255);
        const SDL_FRect box{pickup.position.x - 19.0f, pickup.position.y - 13.0f, 38.0f, 26.0f};
        SDL_RenderRect(renderer, &box);
        DrawTextCentered(renderer, pickup.position.x, pickup.position.y - 4.0f, shotgun ? "SG" : "UZI");
    }
}

void DrawPlayerSprite(SDL_Renderer* renderer, SDL_Texture* texture, const SDL_FRect& rect,
                      const PlayerStatus& status) {
    if (status.activePowerUp != PowerUpType::uzi) {
        SDL_RenderTexture(renderer, texture, nullptr, &rect);
        return;
    }
    const SDL_FPoint center{rect.w * 0.5f, rect.h * 0.5f};
    const double angle = status.uziAngle * 180.0 / 3.14159265358979323846;
    SDL_RenderTextureRotated(renderer, texture, nullptr, &rect, angle, &center, SDL_FLIP_NONE);
}

// Host player always uses the "player" sprites, guest player the "player2" sprites, on both screens.
const std::array<std::array<SDL_Texture*, 4>, 4>& FramesFor(const AppContext* app, uint8_t owner) {
    const uint8_t skin = owner == ownerHostPlayer ? app->hostSkin : static_cast<uint8_t>(1 - app->hostSkin);
    return skin == 0 ? app->playerFrames : app->player2Frames;
}

SDL_Texture* WeaponTextureFor(const AppContext* app, uint8_t owner, const PlayerStatus& status) {
    if (status.activePowerUp == PowerUpType::shotgun) return app->shotgunTexture;
    if (status.activePowerUp == PowerUpType::uzi) return app->uziTexture;
    return SkinForOwner(app, owner) == 1 ? app->pistolTexture : app->rifleTexture;
}

Vector2 WeaponAimFor(const PlayerStatus& status, Vector2 aim) {
    if (status.activePowerUp == PowerUpType::uzi) {
        return {std::cos(status.uziAngle), std::sin(status.uziAngle)};
    }
    return aim;
}

void DrawWorld(AppContext* app) {
    SDL_Renderer* renderer = app->renderer;
    const SceneArt& art = app->sceneArt;

    // Background
    if (art.background) {
        SDL_RenderTexture(renderer, art.background, nullptr, nullptr);
    } else {
        SDL_SetRenderDrawColor(renderer, 38, 52, 32, SDL_ALPHA_OPAQUE);
        SDL_RenderClear(renderer);
    }

    // Stage 3: the cabin floor
    if (stageInfo[app->stage].cabin && app->phase != GamePhase::Title) {
        if (art.cabinFloor) {
            SDL_RenderTextureTiled(renderer, art.cabinFloor, nullptr, 1.0f, &cabinFloorRect);
        } else {
            SDL_SetRenderDrawColor(renderer, 120, 84, 52, 255);
            SDL_RenderFillRect(renderer, &cabinFloorRect);
        }
    }

    // Stumps and rubble of destroyed trees/rocks (flat on the ground)
    for (const Obstacle& obstacle : app->obstacles) {
        if (obstacle.IsStanding()) continue;
        SDL_Texture* debris = InfoFor(obstacle.type).isRock ? art.rubble : art.stump;
        if (debris) DrawTextureCentered(renderer, debris, obstacle.position);
    }

    // Standing trees and rocks: darker as they take damage, red flash when hit
    for (const Obstacle& obstacle : app->obstacles) {
        if (!obstacle.IsStanding()) continue;
        const ObstacleInfo& info = InfoFor(obstacle.type);
        const float health = static_cast<float>(obstacle.hp) / static_cast<float>(info.maxHp);
        SDL_Texture* texture = art.obstacles[static_cast<size_t>(obstacle.type)];
        if (texture) {
            const Uint8 shade = static_cast<Uint8>(255.0f * (0.55f + 0.45f * health));
            if (obstacle.hitFlash > 0.0f) SDL_SetTextureColorMod(texture, 255, 140, 140);
            else SDL_SetTextureColorMod(texture, shade, shade, shade);
            DrawTextureCentered(renderer, texture, obstacle.position);
            SDL_SetTextureColorMod(texture, 255, 255, 255);
        } else {
            if (info.isRock) SDL_SetRenderDrawColor(renderer, 130, 130, 128, 255);
            else SDL_SetRenderDrawColor(renderer, 40, 90, 50, 255);
            DrawCircle(renderer, obstacle.position, info.radius);
        }
        if (obstacle.hp < info.maxHp) {
            DrawHealthBar(renderer, {obstacle.position.x, obstacle.position.y - info.radius - 12.0f},
                          34.0f, health, 230, 200, 90);
        }
    }

    // Cabin walls: log texture; windows are open gaps with a sill on each side
    for (const Wall& wall : app->walls) {
        const SDL_FRect& r = wall.rect;
        if (!wall.window) {
            if (art.cabinWall) {
                SDL_RenderTextureTiled(renderer, art.cabinWall, nullptr, 1.0f, &r);
            } else {
                SDL_SetRenderDrawColor(renderer, 92, 60, 36, 255);
                SDL_RenderFillRect(renderer, &r);
            }
            SDL_SetRenderDrawColor(renderer, 40, 26, 16, 255);
            SDL_RenderRect(renderer, &r);
        } else {
            SDL_SetRenderDrawColor(renderer, 160, 120, 80, 255);
            const bool horizontal = r.w > r.h;
            const SDL_FRect a = horizontal ? SDL_FRect{r.x, r.y, r.w, 3.0f} : SDL_FRect{r.x, r.y, 3.0f, r.h};
            const SDL_FRect b = horizontal ? SDL_FRect{r.x, r.y + r.h - 3.0f, r.w, 3.0f}
                                           : SDL_FRect{r.x + r.w - 3.0f, r.y, 3.0f, r.h};
            SDL_RenderFillRect(renderer, &a);
            SDL_RenderFillRect(renderer, &b);
        }
    }

    // Dropped pickups sit on the floor and are collected by walking over them.
    for (const Pickup& pickup : app->pickups) DrawPickup(app, pickup);

    // Bullets: mine yellow, partner's green, enemies' red
    for (const Bullet& bullet : app->bullets) {
        if (bullet.owner == ownerEnemy) {
            SDL_SetRenderDrawColor(renderer, 255, 80, 60, SDL_ALPHA_OPAQUE);
            DrawCircle(renderer, bullet.position, 5.0f);
            continue;
        }
        if (bullet.owner == MyOwnerId()) SDL_SetRenderDrawColor(renderer, 255, 220, 90, SDL_ALPHA_OPAQUE);
        else SDL_SetRenderDrawColor(renderer, 150, 240, 160, SDL_ALPHA_OPAQUE);
        DrawFilledRect(renderer, bullet.position.x - 4.0f, bullet.position.y - 4.0f, 8.0f, 8.0f);
    }

    // Enemies: animated sprite (red flash when hit), health bar once damaged.
    // Falls back to the old circle if the enemy sprites aren't loaded.
    constexpr float enemyDrawWidth = 42.0f;
    constexpr float enemyDrawHeight = 62.0f;
    for (const Enemy& enemy : app->enemies) {
        SDL_Texture* texture = app->enemyFrames[static_cast<size_t>(enemy.facing)][enemy.animationFrame];
        if (texture) {
            if (enemy.hitFlash > 0.0f) SDL_SetTextureColorMod(texture, 255, 90, 90);
            const SDL_FRect rect{enemy.position.x - enemyDrawWidth * 0.5f,
                                 enemy.position.y - enemyDrawHeight * 0.5f,
                                 enemyDrawWidth, enemyDrawHeight};
            SDL_RenderTexture(renderer, texture, nullptr, &rect);
            SDL_SetTextureColorMod(texture, 255, 255, 255);
        } else {
            if (enemy.hitFlash > 0.0f) SDL_SetRenderDrawColor(renderer, 255, 255, 255, SDL_ALPHA_OPAQUE);
            else SDL_SetRenderDrawColor(renderer, 235, 115, 85, SDL_ALPHA_OPAQUE);
            DrawCircle(renderer, enemy.position, enemyRadius);
        }
        if (enemy.hp < enemy.maxHp) {
            const float barY = enemy.position.y - (texture ? enemyDrawHeight * 0.5f : enemyRadius) - 8.0f;
            DrawHealthBar(renderer, {enemy.position.x, barY}, 26.0f,
                          static_cast<float>(enemy.hp) / static_cast<float>(enemy.maxHp), 235, 80, 70);
        }
    }

    // Me
    const PlayerStatus& me = app->players[MyOwnerId()];
    if (!me.IsAlive()) {
        SDL_SetRenderDrawColor(renderer, 120, 120, 130, 140);
        DrawFilledRect(renderer, app->player.x - playerSize * 0.5f, app->player.y - playerSize * 0.5f, playerSize, playerSize);
    } else if (BlinkVisible(me)) {
        // The four numbered player frames loop while moving; frame 1 is used while idle.
        SDL_Texture* playerTexture = FramesFor(app, MyOwnerId())[static_cast<size_t>(app->facing)][app->animationFrame];
        const SDL_FRect playerRect{app->player.x - playerDrawWidth * 0.5f,
                                   app->player.y - playerDrawHeight * 0.5f,
                                   playerDrawWidth, playerDrawHeight};
        if (playerTexture) {
            DrawPlayerSprite(renderer, playerTexture, playerRect, me);
        } else {
            SDL_SetRenderDrawColor(renderer, 90, 190, 255, SDL_ALPHA_OPAQUE); // no sprite: plain blue square
            DrawFilledRect(renderer, app->player.x - playerSize * 0.5f,
                           app->player.y - playerSize * 0.5f, playerSize, playerSize);
        }
    }
    if (me.IsAlive() && BlinkVisible(me)) {
        DrawWeapon(renderer, WeaponTextureFor(app, MyOwnerId(), me), app->player,
                   WeaponAimFor(me, app->aimDirection));
    }

    // The other phone's player (their own sprite set; green square if sprites are missing)
    const uint8_t partnerId = MyOwnerId() == ownerHostPlayer ? ownerGuestPlayer : ownerHostPlayer;
    const PlayerStatus& partner = app->players[partnerId];
    if (HasRemotePlayer(app)) {
        SDL_Texture* texture = FramesFor(app, partnerId)[static_cast<size_t>(app->remoteFacing)][app->remoteAnimationFrame];
        const SDL_FRect rect{app->remotePlayer.x - playerDrawWidth * 0.5f,
                             app->remotePlayer.y - playerDrawHeight * 0.5f,
                             playerDrawWidth, playerDrawHeight};
        if (!partner.IsAlive()) {
            // Knocked out: drawn faded
            if (texture) {
                SDL_SetTextureAlphaMod(texture, 90);
                SDL_RenderTexture(renderer, texture, nullptr, &rect);
                SDL_SetTextureAlphaMod(texture, 255);
            } else {
                SDL_SetRenderDrawColor(renderer, 120, 130, 120, 140);
                DrawFilledRect(renderer, app->remotePlayer.x - playerSize * 0.5f,
                               app->remotePlayer.y - playerSize * 0.5f, playerSize, playerSize);
            }
        } else if (BlinkVisible(partner)) {
            if (texture) {
                DrawPlayerSprite(renderer, texture, rect, partner);
            } else {
                SDL_SetRenderDrawColor(renderer, 110, 230, 120, SDL_ALPHA_OPAQUE);
                DrawFilledRect(renderer, app->remotePlayer.x - playerSize * 0.5f,
                               app->remotePlayer.y - playerSize * 0.5f, playerSize, playerSize);
            }
        }
        if (partner.IsAlive() && BlinkVisible(partner)) {
            DrawWeapon(renderer, WeaponTextureFor(app, partnerId, partner), app->remotePlayer,
                       WeaponAimFor(partner, app->remoteAim));
        }
    }
    

    // HUD: local ammo and kills sit below health; partner status follows below it.
    DrawHearts(renderer, screenWidth - 10.0f, 10.0f, me, 230, 60, 60);
    DrawAmmoIndicator(renderer, screenWidth - 55.0f, 28.0f, me,
                      AmmoCapacityForOwner(app, MyOwnerId()), 255, 203, 89);
    {
        char killText[32];
        SDL_snprintf(killText, sizeof(killText), "%s KILLS %d", NameFor(app, MyOwnerId()).c_str(), me.kills);
        SDL_SetRenderDrawColor(renderer, 255, 220, 140, SDL_ALPHA_OPAQUE);
        DrawTextCentered(renderer, screenWidth - 55.0f, 40.0f, killText);
    }
    if (HasRemotePlayer(app)) {
        DrawHearts(renderer, screenWidth - 10.0f, 58.0f, partner, 110, 230, 120);
        DrawAmmoIndicator(renderer, screenWidth - 55.0f, 76.0f, partner,
                          AmmoCapacityForOwner(app, partnerId), 150, 240, 160);
        char killText[32];
        SDL_snprintf(killText, sizeof(killText), "%s KILLS %d", NameFor(app, partnerId).c_str(), partner.kills);
        SDL_SetRenderDrawColor(renderer, 150, 240, 160, SDL_ALPHA_OPAQUE);
        DrawTextCentered(renderer, screenWidth - 55.0f, 88.0f, killText);
    }
    if (!me.IsAlive()) {
        char text[64];
        SDL_snprintf(text, sizeof(text), "KNOCKED OUT - back in %d", static_cast<int>(std::ceil(me.respawn)));
        SDL_SetRenderDrawColor(renderer, 255, 230, 230, 255);
        DrawTextCentered(renderer, screenWidth * 0.5f, screenHeight * 0.5f - 60.0f, text);
    } else if (app->noAmmoTimer > 0.0f && me.ammo <= 0) {
        const float msgX = std::clamp(app->player.x, 56.0f, screenWidth - 56.0f);
        const float msgY = std::max(18.0f, app->player.y - playerDrawHeight * 0.5f - 22.0f);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 200);
        DrawBigText(renderer, msgX + 1.5f, msgY + 1.5f, "no ammo", 1.5f);
        SDL_SetRenderDrawColor(renderer, 255, 110, 90, 255);
        DrawBigText(renderer, msgX, msgY, "no ammo", 1.5f);
    }
}

void FillScreen(SDL_Renderer* renderer, Uint8 r, Uint8 g, Uint8 b, float alpha) {
    SDL_SetRenderDrawColor(renderer, r, g, b, static_cast<Uint8>(255.0f * std::clamp(alpha, 0.0f, 1.0f)));
    const SDL_FRect all{0.0f, 0.0f, static_cast<float>(screenWidth), static_cast<float>(screenHeight)};
    SDL_RenderFillRect(renderer, &all);
}

void DrawButton(SDL_Renderer* renderer, const SDL_FRect& rect, const char* label, bool enabled) {
    SDL_SetRenderDrawColor(renderer, enabled ? 170 : 70, enabled ? 50 : 60, enabled ? 40 : 60, 235);
    SDL_RenderFillRect(renderer, &rect);
    SDL_SetRenderDrawColor(renderer, 255, 220, 160, 255);
    SDL_RenderRect(renderer, &rect);
    DrawBigText(renderer, rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f - 8.0f, label, 2.0f);
}

void DrawUsbDiagnostics(const AppContext* app) {
    SDL_SetRenderDrawColor(app->renderer, 200, 210, 230, SDL_ALPHA_OPAQUE);
    SDL_RenderDebugText(app->renderer, 10.0f, 10.0f, usb::status().c_str());
    if (usb::isConnected()) {
        char line[128];
        SDL_snprintf(line, sizeof(line), "v%d other:v%d  in/s: player %d world %d  junk %d  rejected %d",
                     protocolVersion, app->otherProtocol, app->ratePlayer, app->rateSnapshot,
                     app->totalBad, app->totalRejected);
        SDL_RenderDebugText(app->renderer, 10.0f, 22.0f, line);
        if (app->otherProtocol >= 0 && app->otherProtocol != protocolVersion) {
            SDL_SetRenderDrawColor(app->renderer, 255, 90, 90, SDL_ALPHA_OPAQUE);
            DrawTextCentered(app->renderer, screenWidth * 0.5f, screenHeight * 0.5f - 90.0f,
                             "OTHER PHONE HAS A DIFFERENT BUILD - install the same build on both");
        }
    }
}

// Stage name, enemies left, the run between stages and the fades.
void DrawStageOverlay(AppContext* app) {
    SDL_Renderer* renderer = app->renderer;
    const StageInfo& info = stageInfo[app->stage];
    char text[64];
    if (app->phase == GamePhase::Playing) {
        const bool finalWave = std::any_of(app->enemies.begin(), app->enemies.end(),
                                           [](const Enemy& enemy) { return enemy.maxHp > enemyMaxHp; });
        SDL_snprintf(text, sizeof(text), finalWave ? "STAGE %d   FINAL WAVE   ENEMIES LEFT %d"
                                                   : "STAGE %d   ENEMIES LEFT %d", app->stage + 1, app->enemiesLeft);
        if (finalWave) SDL_SetRenderDrawColor(renderer, 255, 120, 90, 255);
        else SDL_SetRenderDrawColor(renderer, 240, 230, 200, 255);
        DrawTextCentered(renderer, screenWidth * 0.5f, 12.0f, text);

        if (app->phaseTimer < fadeInTime) FillScreen(renderer, 0, 0, 0, 1.0f - app->phaseTimer / fadeInTime);
        if (app->phaseTimer < info.introTime) {
            SDL_SetRenderDrawColor(renderer, 255, 225, 150, 255);
            DrawBigText(renderer, screenWidth * 0.5f, screenHeight * 0.5f - 120.0f, info.title, 3.0f);
            SDL_snprintf(text, sizeof(text), "%d enemies in waves of %d", info.totalEnemies, info.waveSize);
            SDL_SetRenderDrawColor(renderer, 230, 230, 230, 255);
            DrawBigText(renderer, screenWidth * 0.5f, screenHeight * 0.5f - 80.0f, text, 1.5f);
        }
    } else if (app->phase == GamePhase::Transition) {
        SDL_SetRenderDrawColor(renderer, 255, 225, 150, 255);
        DrawBigText(renderer, screenWidth * 0.5f, screenHeight * 0.5f - 120.0f, "AREA CLEARED - MOVE OUT!", 3.0f);
        if (app->phaseTimer > transitionRunTime) {
            FillScreen(renderer, 0, 0, 0, (app->phaseTimer - transitionRunTime) / (transitionTime - transitionRunTime));
        }
    }
}

// The scoreboard: best 10 runs. Completed runs by fastest time, then DNF runs by total kills.
void DrawLeaderboardPanel(const AppContext* app) {
    SDL_Renderer* renderer = app->renderer;
    constexpr float panelX = 465.0f;
    constexpr float panelY = 135.0f;
    constexpr float panelW = 460.0f;
    constexpr float panelH = 380.0f;
    // Column positions (left edges)
    constexpr float rankX = panelX + 22.0f, p1X = panelX + 84.0f, p2X = panelX + 160.0f;
    constexpr float timeX = panelX + 246.0f, killsX = panelX + 352.0f;
    constexpr float firstRowY = panelY + 84.0f, rowGap = 27.0f, rowScale = 1.5f;

    SDL_SetRenderDrawColor(renderer, 18, 22, 28, 225);
    DrawFilledRect(renderer, panelX, panelY, panelW, panelH);
    SDL_SetRenderDrawColor(renderer, 160, 140, 100, 255);
    const SDL_FRect panelBorder{panelX, panelY, panelW, panelH};
    SDL_RenderRect(renderer, &panelBorder);

    const float panelCenterX = panelX + panelW * 0.5f;
    SDL_SetRenderDrawColor(renderer, 255, 215, 140, 255);
    DrawBigText(renderer, panelCenterX, panelY + 16.0f, "SCOREBOARD", 2.0f);

    SDL_SetRenderDrawColor(renderer, 175, 190, 210, 255);
    DrawTextAt(renderer, rankX, panelY + 54.0f, "RANK", 1.0f);
    DrawTextAt(renderer, p1X, panelY + 54.0f, "P1", 1.0f);
    DrawTextAt(renderer, p2X, panelY + 54.0f, "P2", 1.0f);
    DrawTextAt(renderer, timeX, panelY + 54.0f, "TIME", 1.0f);
    DrawTextAt(renderer, killsX, panelY + 54.0f, "KILLS", 1.0f);
    SDL_SetRenderDrawColor(renderer, 75, 90, 110, 255);
    SDL_RenderLine(renderer, panelX + 16.0f, panelY + 70.0f, panelX + panelW - 16.0f, panelY + 70.0f);

    if (app->leaderboard.empty()) {
        SDL_SetRenderDrawColor(renderer, 165, 175, 190, 255);
        DrawTextCentered(renderer, panelCenterX, panelY + 200.0f, "NO RUNS YET - GO HOLD THE RIDGE");
        return;
    }

    for (size_t i = 0; i < app->leaderboard.size() && i < maxLeaderboardEntries; ++i) {
        const ScoreEntry& entry = app->leaderboard[i];
        const float y = firstRowY + static_cast<float>(i) * rowGap;
        if (entry.latest) { // the run that just ended
            SDL_SetRenderDrawColor(renderer, 90, 70, 30, 200);
            DrawFilledRect(renderer, panelX + 10.0f, y - 6.0f, panelW - 20.0f, 24.0f);
        }
        if (entry.latest) SDL_SetRenderDrawColor(renderer, 150, 240, 160, 255);
        else if (i == 0) SDL_SetRenderDrawColor(renderer, 255, 220, 100, 255);
        else SDL_SetRenderDrawColor(renderer, 225, 232, 240, 255);
        char text[16];
        SDL_snprintf(text, sizeof(text), "%zu.", i + 1);
        DrawTextAt(renderer, rankX, y, text, rowScale);
        DrawTextAt(renderer, p1X, y, entry.p1Name.c_str(), rowScale);
        DrawTextAt(renderer, p2X, y, entry.p2Name.c_str(), rowScale);
        DrawTextAt(renderer, timeX, y, entry.completed ? FormatTime(entry.seconds).c_str() : "DNF", rowScale);
        SDL_snprintf(text, sizeof(text), "%d", entry.TotalKills());
        DrawTextAt(renderer, killsX, y, text, rowScale);
    }
    SDL_SetRenderDrawColor(renderer, 130, 140, 155, 255);
    DrawTextCentered(renderer, panelCenterX, panelY + panelH - 18.0f, "FASTEST CLEAR FIRST - DNF RANKED BY KILLS");
}

// Title screen (RUBY RIDGE, players, skins, leaderboard, start) and the victory screen.
void DrawMenu(AppContext* app) {
    SDL_Renderer* renderer = app->renderer;
    if (app->sceneArt.background) SDL_RenderTexture(renderer, app->sceneArt.background, nullptr, nullptr);
    FillScreen(renderer, 0, 0, 0, 0.55f);

    const bool connected = HasRemotePlayer(app);
    const bool inCharge = IsInCharge();

    // Victory / game over: title across the top, this run on the left, the scoreboard on the right.
    if (app->phase == GamePhase::Victory || app->phase == GamePhase::GameOver) {
        const bool won = app->phase == GamePhase::Victory;
        const char* title = won ? "YOU HELD THE RIDGE" : "THE RIDGE HAS FALLEN";
        if (won) SDL_SetRenderDrawColor(renderer, 120, 70, 0, 255);
        else SDL_SetRenderDrawColor(renderer, 120, 0, 0, 255);
        DrawBigText(renderer, screenWidth * 0.5f + 4.0f, 44.0f, title, 5.0f); // shadow
        if (won) SDL_SetRenderDrawColor(renderer, 255, 210, 120, 255);
        else SDL_SetRenderDrawColor(renderer, 235, 70, 60, 255);
        DrawBigText(renderer, screenWidth * 0.5f, 40.0f, title, 5.0f);

        char text[64];
        SDL_SetRenderDrawColor(renderer, 230, 230, 230, 255);
        if (won) DrawBigText(renderer, 240.0f, 160.0f, "All three stages cleared", 1.5f);
        else {
            SDL_snprintf(text, sizeof(text), "Both went down on stage %d", app->stage + 1);
            DrawBigText(renderer, 240.0f, 160.0f, text, 1.5f);
        }
        SDL_SetRenderDrawColor(renderer, 255, 225, 150, 255);
        SDL_snprintf(text, sizeof(text), "TIME %s", won ? FormatTime(app->runTime).c_str() : "DNF");
        DrawBigText(renderer, 240.0f, 200.0f, text, 3.0f);
        SDL_snprintf(text, sizeof(text), "%s  KILLS %d", NameFor(app, ownerHostPlayer).c_str(),
                     app->players[ownerHostPlayer].kills);
        DrawBigText(renderer, 240.0f, 280.0f, text, 2.0f);
        if (connected || app->players[ownerGuestPlayer].kills > 0) {
            SDL_snprintf(text, sizeof(text), "%s  KILLS %d", NameFor(app, ownerGuestPlayer).c_str(),
                         app->players[ownerGuestPlayer].kills);
            DrawBigText(renderer, 240.0f, 318.0f, text, 2.0f);
        }
        if (inCharge) DrawButton(renderer, startButton, "BACK TO TITLE", true);
        else DrawBigText(renderer, 240.0f, startButton.y + 24.0f, "Waiting for host...", 1.5f);
        DrawLeaderboardPanel(app);
        return;
    }

    // Title
    SDL_SetRenderDrawColor(renderer, 200, 40, 40, 255); // shadow
    DrawBigText(renderer, screenWidth * 0.5f + 5.0f, 45.0f, "RUBY RIDGE", 7.0f);
    SDL_SetRenderDrawColor(renderer, 255, 215, 140, 255);
    DrawBigText(renderer, screenWidth * 0.5f, 40.0f, "RUBY RIDGE", 7.0f);

    // Player previews (2x size, idle frame facing down) on the left column, each with its name.
    // Your own name has arrows: tap above / below a letter to change it.
    auto drawPreview = [&](uint8_t owner, const char* label) {
        const float centerX = PreviewCenterX(app, owner);
        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        DrawBigText(renderer, centerX, 106.0f, label, 1.25f);
        SDL_Texture* texture = FramesFor(app, owner)[static_cast<size_t>(Facing::Down)][0];
        const SDL_FRect rect{centerX - playerDrawWidth, 122.0f, playerDrawWidth * 2.0f, playerDrawHeight * 2.0f};
        if (texture) {
            SDL_RenderTexture(renderer, texture, nullptr, &rect);
        } else {
            SDL_SetRenderDrawColor(renderer, owner == ownerHostPlayer ? 90 : 110, owner == ownerHostPlayer ? 190 : 230,
                                   owner == ownerHostPlayer ? 255 : 120, 255);
            DrawFilledRect(renderer, centerX - 28.0f, 160.0f, 56.0f, 56.0f);
        }
        const std::string name = NameFor(app, owner);
        const bool mine = owner == MyOwnerId();
        for (int i = 0; i < nameLength; ++i) {
            const float x = centerX + static_cast<float>(i - 1) * nameLetterGap;
            const char letter[2] = {name[i], '\0'};
            if (mine) SDL_SetRenderDrawColor(renderer, 255, 215, 140, 255);
            else SDL_SetRenderDrawColor(renderer, 235, 235, 235, 255);
            DrawBigText(renderer, x, nameLetterY, letter, 2.5f);
            if (mine) {
                DrawTriangle(renderer, NameArrowRect(app, i, true), true, {1.0f, 0.85f, 0.55f, 1.0f});
                DrawTriangle(renderer, NameArrowRect(app, i, false), false, {1.0f, 0.85f, 0.55f, 1.0f});
            }
        }
    };
    const bool iAmHost = MyOwnerId() == ownerHostPlayer;
    if (connected) {
        drawPreview(ownerHostPlayer, iAmHost ? "P1 (YOU)" : "P1");
        drawPreview(ownerGuestPlayer, iAmHost ? "P2" : "P2 (YOU)");
        if (iAmHost) DrawButton(renderer, swapSkinsButton, "SWAP SKINS", true);
        else {
            SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
            DrawBigText(renderer, 240.0f, swapSkinsButton.y + 14.0f, "The host picks the skins", 1.5f);
        }
    } else {
        drawPreview(ownerHostPlayer, "YOU");
        DrawButton(renderer, swapSkinsButton, "SWAP SKINS", true); // solo: pick your skin too
        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        DrawBigText(renderer, 240.0f, startButton.y + startButton.h + 16.0f,
                    "Plug in a second phone for 2 players", 1.25f);
    }

    if (inCharge) {
        DrawButton(renderer, startButton, "START", true);
    } else {
        SDL_SetRenderDrawColor(renderer, 255, 225, 150, 255);
        DrawBigText(renderer, 240.0f, startButton.y + 24.0f, "Waiting for host...", 1.5f);
    }

    DrawLeaderboardPanel(app);
}
SDL_AppResult SDL_AppIterate(void* appstate) {
    auto* app = static_cast<AppContext*>(appstate);
    const Uint64 now = SDL_GetTicks();
    const float deltaTime = std::min(static_cast<float>(now - app->previousFrameTime) / 1000.0f, 0.05f);
    app->previousFrameTime = now;

    Vector2 movement = app->stickInput;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    movement.x += static_cast<float>(keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT])
                - static_cast<float>(keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT]);
    movement.y += static_cast<float>(keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])
                - static_cast<float>(keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP]);

    if (app->gamepad) {
        constexpr float deadZone = 7849.0f;
        const float x = static_cast<float>(SDL_GetGamepadAxis(app->gamepad, SDL_GAMEPAD_AXIS_LEFTX));
        const float y = static_cast<float>(SDL_GetGamepadAxis(app->gamepad, SDL_GAMEPAD_AXIS_LEFTY));
        if (std::abs(x) > deadZone || std::abs(y) > deadZone) {
            movement.x += x / 32767.0f;
            movement.y += y / 32767.0f;
        }
        const bool shootDown = SDL_GetGamepadButton(app->gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
        if (shootDown && !app->gamepadShootWasDown) {
            app->shootRequested = true;
        }
        app->gamepadShootWasDown = shootDown;
    }

    const bool keyboardShoot = keys[SDL_SCANCODE_SPACE];
    const bool gamepadShoot = app->gamepad && SDL_GetGamepadButton(app->gamepad, SDL_GAMEPAD_BUTTON_SOUTH);
    const bool aimStickFiring = (app->draggingAimStick || app->hasAimFinger)
        && !app->aimTapCandidate
        && Length(app->aimStickInput) > 0.12f;
    const bool shouldShoot = app->shootHeld || keyboardShoot || gamepadShoot || aimStickFiring;
    if (shouldShoot) {
        app->fireTimer -= deltaTime;
        if (app->fireTimer <= 0.0f) {
            app->shootRequested = true;
            app->fireTimer = fireInterval;
        }
    } else {
        app->fireTimer = 0.0f;
    }

    // Read what the other phone sent first, so the guest knows the current phase and stage.
    ProcessIncomingMessages(app);
    if (!IsInCharge()) app->phaseTimer += deltaTime; // smooth between the host's snapshots

    const bool playing = app->phase == GamePhase::Playing;
    // Start of a stage: run in from the left edge to the start position (through the cabin door in stage 3).
    const Vector2 startPosition = StartPosition(app->stage, MyOwnerId());
    const Vector2 toStart{startPosition.x - app->player.x, startPosition.y - app->player.y};
    const bool runningIn = playing && app->phaseTimer < stageInfo[app->stage].introTime && Length(toStart) > 4.0f;
    const bool running = app->phase == GamePhase::Transition || runningIn;
    const bool iAmAlive = app->players[MyOwnerId()].IsAlive(); // knocked-out players can't move or shoot

    if (runningIn) {
        movement = Normalized(toStart);
        app->shootRequested = false;
    } else if (running) {
        // Between stages: both players run off to the right together (no controls).
        movement = app->phaseTimer < transitionRunTime ? Vector2{1.0f, 0.0f} : Vector2{};
        app->shootRequested = false;
    } else if (!playing) {
        movement = {};
        app->shootRequested = false;
    }

    const float movementLength = Length(movement);
    if ((iAmAlive || running) && movementLength > 0.12f) {
        const Vector2 direction = Normalized(movement);
        const float speed = runningIn ? entryRunSpeed : running ? playerSpeed * 1.1f : playerSpeed;
        float step = speed * deltaTime;
        if (runningIn) step = std::min(step, Length(toStart)); // stop exactly on the start position
        app->player.x += direction.x * step;
        app->player.y += direction.y * step;
        app->aimDirection = direction;
    }
    UpdatePlayerAnimation(app, (iAmAlive || running) ? movement : Vector2{}, deltaTime); // facing + walk frame

    if (!running) { // (while running in/out between stages, players may be off screen)
        app->player.x = std::clamp(app->player.x, playerSize * 0.5f, screenWidth - playerSize * 0.5f);
        app->player.y = std::clamp(app->player.y, playerSize * 0.5f, screenHeight - playerSize * 0.5f);
        PushOutOfObstacles(app, app->player, playerHitRadius); // can't walk through trees and rocks
        PushOutOfWalls(app, app->player, playerHitRadius);     // ...or cabin walls
    }

    if (app->shootRequested) {
        if (!iAmAlive) {
            // no shooting while knocked out
        } else {
            const PlayerStatus& status = app->players[MyOwnerId()];
            if (status.activePowerUp == PowerUpType::uzi) {
                // Uzi power-up sprays automatically while it is active.
            } else if (status.activePowerUp == PowerUpType::shotgun) {
                if (app->shotgunCooldown <= 0.0f) { // still recovering from the last blast? then nothing
                    if (IsInCharge()) FireShotgunBurst(app, app->player, app->aimDirection, MyOwnerId());
                    else SendFire(app);
                    app->shotgunCooldown = shotgunKickbackTime;
                    app->player.x -= app->aimDirection.x * shotgunRecoil; // kicked back, away from the shot
                    app->player.y -= app->aimDirection.y * shotgunRecoil;
                }
            } else if (ConsumeAmmo(app, MyOwnerId())) {
                if (IsInCharge()) FirePlayerWeapon(app, app->player, app->aimDirection, MyOwnerId());
                else SendFire(app); // the host creates our bullet and it comes back in the next snapshot
            } else {
                app->noAmmoTimer = 0.8f;
            }
        }
        app->shootRequested = false;
    }

    app->shotgunCooldown = std::max(0.0f, app->shotgunCooldown - deltaTime);
    if (app->players[MyOwnerId()].ammo > 0) {
        app->noAmmoTimer = 0.0f;
    } else {
        app->noAmmoTimer = std::max(0.0f, app->noAmmoTimer - deltaTime);
    }

    // Tell the other phone where we are.
    SendMyPlayer(app);

    // Only the phone in charge runs the game; the guest draws the latest snapshot from the host.
    if (IsInCharge()) {
        UpdateGameFlow(app, deltaTime);
        if (app->phase == GamePhase::Playing) {
            UpdateWorld(app, deltaTime);
        }
        if (usb::isConnected()) {
            SendSnapshot(app);
        }
    }

    UpdateMusic(app);
    UpdateEffects(app, deltaTime);
    // Animate enemies on both phones; guests use the current direction from the host snapshot.
    for (Enemy& enemy : app->enemies) {
        if (std::abs(enemy.direction.x) > std::abs(enemy.direction.y)) {
            enemy.facing = enemy.direction.x < 0.0f ? Facing::Left : Facing::Right;
        } else if (std::abs(enemy.direction.y) > 0.0001f) {
            enemy.facing = enemy.direction.y < 0.0f ? Facing::Up : Facing::Down;
        }
        enemy.animationTimer += deltaTime;
        while (enemy.animationTimer >= playerAnimationFrameTime) {
            enemy.animationTimer -= playerAnimationFrameTime;
            enemy.animationFrame = (enemy.animationFrame + 1) % 4;
        }
    }

    if (IsMenuPhase(app->phase)) {
        DrawMenu(app);
    } else {
        DrawWorld(app);
        DrawStageOverlay(app);
    }
    DrawUsbDiagnostics(app);

    if (app->phase != GamePhase::Playing) {
        SDL_RenderPresent(app->renderer);
        return SDL_APP_CONTINUE;
    }

    // Draw a simple on-screen joystick and shoot button for mouse or touch-style input.
    const Vector2 stickCenter = StickCenter();
    SDL_SetRenderDrawColor(app->renderer, 70, 80, 100, SDL_ALPHA_OPAQUE);
    DrawCircle(app->renderer, stickCenter, stickRadius);
    SDL_SetRenderDrawColor(app->renderer, 135, 150, 180, SDL_ALPHA_OPAQUE);
    const Vector2 stickKnob{stickCenter.x + app->stickInput.x * stickRadius,
                            stickCenter.y + app->stickInput.y * stickRadius};
    DrawCircle(app->renderer, stickKnob, 23.0f);

    const Vector2 aimCenter = AimStickCenter();
    SDL_SetRenderDrawColor(app->renderer, 64, 39, 82, SDL_ALPHA_OPAQUE);
    DrawCircle(app->renderer, aimCenter, stickRadius);
    SDL_SetRenderDrawColor(app->renderer, 191, 92, 184, SDL_ALPHA_OPAQUE);
    const Vector2 aimKnob{aimCenter.x + app->aimStickInput.x * stickRadius,
                          aimCenter.y + app->aimStickInput.y * stickRadius};
    DrawCircle(app->renderer, aimKnob, 23.0f);
    SDL_SetRenderDrawColor(app->renderer, 255, 203, 89, SDL_ALPHA_OPAQUE);
    DrawCircle(app->renderer, aimCenter, 5.0f);
    DrawTextCentered(app->renderer, aimCenter.x, aimCenter.y + stickRadius + 10.0f,
                     "AIM / FIRE - CENTER: AUTO-AIM");

    DrawPowerUpButton(app, app->players[MyOwnerId()]);

    SDL_RenderPresent(app->renderer);
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void* appstate, SDL_AppResult) {
    auto* app = static_cast<AppContext*>(appstate);
    if (app) {
        if (app->gamepad) {
            SDL_CloseGamepad(app->gamepad);
        }
        if (app->mixer) {
            MIX_DestroyMixer(app->mixer); // also stops and frees its tracks
        }
        for (auto& [name, audio] : app->loadedMusic) {
            if (audio) MIX_DestroyAudio(audio);
        }
        for (MIX_Audio* sound : app->sounds) {
            if (sound) MIX_DestroyAudio(sound);
        }
        MIX_Quit();
        FreeSceneArt(app->sceneArt);
        DestroySpriteFrames(app->playerFrames);
        DestroySpriteFrames(app->player2Frames);
        DestroySpriteFrames(app->enemyFrames);
        if (app->rifleTexture) SDL_DestroyTexture(app->rifleTexture);
        if (app->shotgunTexture) SDL_DestroyTexture(app->shotgunTexture);
        if (app->pistolTexture) SDL_DestroyTexture(app->pistolTexture);
        if (app->uziTexture) SDL_DestroyTexture(app->uziTexture);
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        delete app;
    }
    SDL_Quit();
}