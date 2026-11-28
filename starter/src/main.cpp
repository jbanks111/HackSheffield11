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
constexpr float enemyRadius = 16.0f;
constexpr float fireInterval = 0.22f;
constexpr float playerAnimationFrameTime = 0.12f;
constexpr float playerDrawWidth = 46.0f;
constexpr float playerDrawHeight = 68.0f;
constexpr int enemiesPerWave = 3;
constexpr int totalEnemiesLevel1 = 12;   // 4 waves of 3
constexpr float timeBetweenWaves = 2.0f; // pause after a wave is cleared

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

// ---- Combat tuning (change these freely) ----
constexpr int playerMaxHp = 5;
constexpr int enemyMaxHp = 3;
constexpr int playerAmmoCapacity = 10;
constexpr float ammoReloadDelay = 2.0f;
constexpr float ammoRegenInterval = 0.25f;
constexpr float playerHitRadius = 14.0f;
constexpr float playerInvulnerableTime = 1.0f; // after being hit
constexpr float playerRespawnTime = 4.0f;      // when knocked out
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
};

struct Enemy {
    Vector2 position;
    Vector2 direction;
    float speed = 70.0f;
    float timeToTurn = 0.0f;
    int hp = enemyMaxHp;
    float shootTimer = 2.0f;
    float hitFlash = 0.0f;
    Facing facing = Facing::Down;   // for the enemy sprite
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
};

enum class ScreenState : uint8_t {
    Start,
    Playing,
};

struct ScoreEntry {
    int p1Kills = 0;
    int p2Kills = 0;
};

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
};

struct AppContext {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Gamepad* gamepad = nullptr;
    std::array<std::array<SDL_Texture*, 4>, 4> playerFrames{};
    std::array<std::array<SDL_Texture*, 4>, 4> player2Frames{};
    std::array<std::array<SDL_Texture*, 4>, 4> enemyFrames{};
    SDL_Texture* rifleTexture = nullptr;
    SDL_Texture* shotgunTexture = nullptr;
    Facing facing = Facing::Down;
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
    Vector2 player{screenWidth * 0.5f, screenHeight * 0.5f};
    Vector2 aimDirection{1.0f, 0.0f};
    Vector2 stickInput{};
    Vector2 aimStickInput{};
    std::vector<Bullet> bullets;
    std::vector<Enemy> enemies;
    std::vector<Obstacle> obstacles;
    std::array<PlayerStatus, 2> players{}; // [0] host player, [1] guest player
    SceneArt sceneArt;
    std::mt19937 randomEngine{std::random_device{}()};
    Uint64 previousFrameTime = 0;
    float enemySpawnTimer = 0.0f;
    float fireTimer = 0.0f;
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
    MIX_Track* musicTrack = nullptr;
    MIX_Audio* music = nullptr;

    // The other phone's player (received over USB)
    Vector2 remotePlayer{};
    Vector2 remoteAim{1.0f, 0.0f};
    Facing remoteFacing = Facing::Down;     // sent by the other phone with its position
    size_t remoteAnimationFrame = 0;
    Uint64 lastRemoteTime = 0;
    std::vector<uint8_t> receiveBuffer;

    // USB link diagnostics (shown under the status line)
    bool wasConnected = false;
    int otherProtocol = -1;          // protocol version the other phone reported (-1 = not heard yet)
    Uint64 lastHelloSent = 0;
    int countPlayer = 0, countSnapshot = 0, countBad = 0, countRejected = 0; // this second
    int ratePlayer = 0, rateSnapshot = 0, totalBad = 0, totalRejected = 0;   // shown on screen
    Uint64 rateWindowStart = 0;

    // The number of enemies spawned so far in the current level. Reset to 0 when starting a new level.
    int enemiesSpawned = 0;   // how many of this level's enemies have appeared so far
    float waveTimer = 1.0f;   // short delay before the first wave
    bool levelComplete = false;

    ScreenState screen = ScreenState::Start;
    std::vector<ScoreEntry> leaderboard; // most recent 10 completed runs
    bool scoreRecorded = false;
};

// Am I the phone that runs the game (enemies, bullets, hits)?
// True for the USB host, and when playing alone.
bool IsInCharge() {
    return !usb::isConnected() || usb::isHost();
}

uint8_t MyOwnerId() {
    return IsInCharge() ? ownerHostPlayer : ownerGuestPlayer;
}

void FireBullet(AppContext* app, Vector2 shooter, Vector2 aim, uint8_t owner) {
    const Vector2 direction = Normalized(aim);
    app->bullets.push_back({
        {shooter.x + direction.x * (playerSize * 0.5f + 8.0f),
         shooter.y + direction.y * (playerSize * 0.5f + 8.0f)},
        direction,
        owner
    });
}

void FirePlayerWeapon(AppContext* app, Vector2 shooter, Vector2 aim, uint8_t owner) {
    const Vector2 direction = Normalized(aim);
    if (owner != ownerGuestPlayer) {
        FireBullet(app, shooter, direction, owner);
        return;
    }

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

bool ConsumeAmmo(AppContext* app, uint8_t owner) {
    PlayerStatus& status = app->players[owner];
    if (!status.IsAlive() || status.ammo <= 0) return false;
    --status.ammo;
    if (status.ammo == 0 && !status.ammoReloading) {
        status.ammoReloading = true;
        status.ammoReloadDelayLeft = ammoReloadDelay;
        status.ammoRegenTimer = ammoRegenInterval;
    }
    return true;
}

void UpdateAmmo(PlayerStatus& status, float deltaTime) {
    if (!status.ammoReloading) return;
    if (status.ammoReloadDelayLeft > 0.0f) {
        status.ammoReloadDelayLeft = std::max(0.0f, status.ammoReloadDelayLeft - deltaTime);
        if (status.ammoReloadDelayLeft > 0.0f) return;
    }

    status.ammoRegenTimer -= deltaTime;
    while (status.ammoRegenTimer <= 0.0f && status.ammo < playerAmmoCapacity) {
        ++status.ammo;
        status.ammoRegenTimer += ammoRegenInterval;
    }
    if (status.ammo >= playerAmmoCapacity) {
        status.ammo = playerAmmoCapacity;
        status.ammoReloading = false;
        status.ammoReloadDelayLeft = 0.0f;
        status.ammoRegenTimer = 0.0f;
    }
}

void BuildKaniksuLevel(AppContext* app);

std::string LeaderboardPath() {
    char* prefPath = SDL_GetPrefPath("HackSheffield", "RubyRidge");
    if (!prefPath) {
        return "leaderboard.txt";
    }
    const std::string path = std::string(prefPath) + "leaderboard.txt";
    SDL_free(prefPath);
    return path;
}

void LoadLeaderboard(AppContext* app) {
    app->leaderboard.clear();
    std::ifstream in(LeaderboardPath());
    int p1Kills = 0;
    int p2Kills = 0;
    while (in >> p1Kills >> p2Kills) {
        app->leaderboard.push_back({std::max(0, p1Kills), std::max(0, p2Kills)});
        if (app->leaderboard.size() >= maxLeaderboardEntries) {
            break;
        }
    }
}

void SaveLeaderboard(const AppContext* app) {
    std::ofstream out(LeaderboardPath(), std::ios::trunc);
    if (!out) {
        SDL_Log("Could not save leaderboard to %s", LeaderboardPath().c_str());
        return;
    }
    for (const ScoreEntry& entry : app->leaderboard) {
        out << entry.p1Kills << ' ' << entry.p2Kills << '\n';
    }
}

void RecordLeaderboardScore(AppContext* app, int p1Kills, int p2Kills) {
    app->leaderboard.insert(app->leaderboard.begin(), {std::max(0, p1Kills), std::max(0, p2Kills)});
    if (app->leaderboard.size() > maxLeaderboardEntries) {
        app->leaderboard.resize(maxLeaderboardEntries);
    }
    SaveLeaderboard(app);
}

void StartNewRun(AppContext* app) {
    app->players = {};
    app->enemies.clear();
    app->bullets.clear();
    BuildKaniksuLevel(app);
    app->player = {screenWidth * 0.5f, screenHeight * 0.5f};
    app->aimDirection = {1.0f, 0.0f};
    app->facing = Facing::Down;
    app->animationFrame = 0;
    app->animationTimer = 0.0f;
    app->enemiesSpawned = 0;
    app->waveTimer = 1.0f;
    app->levelComplete = false;
    app->scoreRecorded = false;
    app->fireTimer = 0.0f;
    app->shootRequested = false;
    app->shootHeld = false;
    app->draggingStick = false;
    app->draggingAimStick = false;
    app->hasStickFinger = false;
    app->hasAimFinger = false;
    app->stickInput = {};
    app->aimStickInput = {};
    app->screen = ScreenState::Playing;
}

// ============================================================================
// USB messages
//
// Every message is: [0xA5 marker][type: 1 byte][payload length: 2 bytes][payload]
// The marker lets the reader find the start of the next message again if anything ever gets out of step.
//
//   Player   (both ways)     position, aim, facing, walk frame, ammo/reload state
//   Fire     (guest -> host) "I pressed shoot": x, y, aimX, aimY
//   Snapshot (host -> guest) screen state, players, obstacles, enemies and bullets
//   Start    (guest -> host) "Start a new run"
//
// The host is in charge: only it moves enemies and bullets and decides hits.
// That way both screens always agree (important later for enemy bullets and lives).
// ============================================================================
enum MessageType : uint8_t {
    messagePlayer = 1,
    messageFire = 2,
    messageSnapshot = 3,
    messageHello = 4,    // "I'm running protocol version N" - sent every second
    messageStart = 5,
};

// Bump this whenever any message layout changes, so mismatched builds are spotted on screen.
constexpr uint8_t protocolVersion = 5;
constexpr uint8_t messageMarker = 0xA5;
constexpr size_t maxMessageLength = 32768;

constexpr size_t maxSnapshotBullets = 500;
constexpr size_t maxSnapshotEnemies = 200;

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

void SendStart() {
    MessageWriter w;
    SendMessage(messageStart, w);
}

void SendSnapshot(const AppContext* app) {
    MessageWriter w;
    w.U8(static_cast<uint8_t>(app->screen));
    w.U8(app->levelComplete ? 1 : 0);
    // Both players' health, ammo, and kills
    for (const PlayerStatus& status : app->players) {
        w.U8(static_cast<uint8_t>(std::max(status.hp, 0)));
        w.U8(status.invulnerable > 0.0f ? 1 : 0);
        w.U16(static_cast<uint16_t>(std::max(status.respawn, 0.0f) * 1000.0f));
        w.U8(static_cast<uint8_t>(status.ammo));
        w.U8(status.ammoReloading ? 1 : 0);
        w.U16(static_cast<uint16_t>(std::clamp(status.ammoReloadDelayLeft, 0.0f, ammoReloadDelay) * 1000.0f));
        w.U16(static_cast<uint16_t>(std::clamp(status.ammoRegenTimer, 0.0f, ammoRegenInterval) * 1000.0f));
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
        w.U8(app->enemies[i].hitFlash > 0.0f ? 1 : 0);
    }
    const size_t bulletCount = std::min(app->bullets.size(), maxSnapshotBullets);
    w.U16(static_cast<uint16_t>(bulletCount));
    for (size_t i = 0; i < bulletCount; ++i) {
        w.Vec(app->bullets[i].position);
        w.Vec(app->bullets[i].direction);
        w.U8(app->bullets[i].owner);
    }
    SendMessage(messageSnapshot, w);
}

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
                PlayerStatus& remoteStatus = app->players[MyOwnerId() == ownerHostPlayer ? ownerGuestPlayer : ownerHostPlayer];
                remoteStatus.ammo = std::min<int>(r.U8(), playerAmmoCapacity);
                remoteStatus.ammoReloading = r.U8() != 0;
                remoteStatus.ammoReloadDelayLeft = r.U16() / 1000.0f;
                remoteStatus.ammoRegenTimer = r.U16() / 1000.0f;
            }
        } else {
            app->countRejected++;
        }
    } else if (type == messageHello) {
        const uint8_t version = r.U8();
        if (r.ok) app->otherProtocol = version;
    } else if (type == messageStart && IsInCharge()) {
        if (app->screen == ScreenState::Start) {
            StartNewRun(app);
        }
    } else if (type == messageFire && IsInCharge()) {
        // The guest pressed shoot: the host creates the bullet.
        const Vector2 position = r.Vec();
        const Vector2 aim = r.Vec();
        if (r.ok && app->screen == ScreenState::Playing && ConsumeAmmo(app, ownerGuestPlayer)) {
            FirePlayerWeapon(app, position, aim, ownerGuestPlayer);
        }
    } else if (type == messageSnapshot && !IsInCharge()) {
        // The host's view of the world replaces ours.
        const uint8_t remoteScreenRaw = r.U8();
        const ScreenState remoteScreen = remoteScreenRaw == static_cast<uint8_t>(ScreenState::Playing)
            ? ScreenState::Playing : ScreenState::Start;
        const bool remoteLevelComplete = r.U8() != 0;
        std::array<PlayerStatus, 2> players{};
        for (PlayerStatus& status : players) {
            status.hp = r.U8();
            status.invulnerable = r.U8() ? 0.1f : 0.0f;
            status.respawn = r.U16() / 1000.0f;
            status.ammo = std::min<int>(r.U8(), playerAmmoCapacity);
            status.ammoReloading = r.U8() != 0;
            status.ammoReloadDelayLeft = r.U16() / 1000.0f;
            status.ammoRegenTimer = r.U16() / 1000.0f;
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
            enemy.hitFlash = r.U8() ? hitFlashTime : 0.0f;
        }
        std::vector<Bullet> bullets(r.U16());
        for (Bullet& bullet : bullets) {
            bullet.position = r.Vec();
            bullet.direction = r.Vec();
            bullet.owner = r.U8();
        }
        if (r.ok) {
            if (app->screen == ScreenState::Playing && remoteScreen == ScreenState::Start
                && remoteLevelComplete && !app->scoreRecorded) {
                RecordLeaderboardScore(app, players[ownerHostPlayer].kills, players[ownerGuestPlayer].kills);
                app->scoreRecorded = true;
            }
            if (app->screen == ScreenState::Start && remoteScreen == ScreenState::Playing) {
                app->player = {screenWidth * 0.5f, screenHeight * 0.5f};
                app->aimDirection = {1.0f, 0.0f};
                app->scoreRecorded = false;
                app->shootRequested = false;
                app->shootHeld = false;
            }
            app->screen = remoteScreen;
            app->levelComplete = remoteLevelComplete;
            app->players = players;
            app->obstacles = std::move(obstacles);
            app->enemies = std::move(enemies);
            app->bullets = std::move(bullets);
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
        if (marker != messageMarker || type < messagePlayer || type > messageStart || length > maxMessageLength) {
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

// Start the background music, looping forever. If anything fails, the game just runs silently.
void StartMusic(AppContext* app) {
    if (!MIX_Init()) {
        SDL_Log("MIX_Init failed: %s", SDL_GetError());
        return;
    }
    app->mixer = MIX_CreateMixerDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (!app->mixer) {
        SDL_Log("MIX_CreateMixerDevice failed: %s", SDL_GetError());
        return;
    }
    // predecode = false: stream the mp3 instead of unpacking the whole song into memory
    app->music = MIX_LoadAudio(app->mixer, AssetPath("music.mp3").c_str(), false);
    if (!app->music) {
        SDL_Log("Could not load music.mp3: %s", SDL_GetError());
        return;
    }
    app->musicTrack = MIX_CreateTrack(app->mixer);
    MIX_SetTrackAudio(app->musicTrack, app->music);
    MIX_SetTrackGain(app->musicTrack, 0.6f); // 1.0 = full volume

    SDL_PropertiesID options = SDL_CreateProperties();
    SDL_SetNumberProperty(options, MIX_PROP_PLAY_LOOPS_NUMBER, -1); // -1 = loop forever
    MIX_PlayTrack(app->musicTrack, options);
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
    if (distance > 20.0f) {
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

void SpawnEnemy(AppContext* app) {
    Vector2 position;
    for (int attempt = 0; attempt < 12; ++attempt) { // find an edge spot that isn't inside a tree/rock
        const int side = std::uniform_int_distribution<int>(0, 3)(app->randomEngine);
        if (side == 0) position = {enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
        if (side == 1) position = {screenWidth - enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
        if (side == 2) position = {RandomFloat(app, enemyRadius, screenWidth - enemyRadius), enemyRadius};
        if (side == 3) position = {RandomFloat(app, enemyRadius, screenWidth - enemyRadius), screenHeight - enemyRadius};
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

// ============================================================================
// Combat
// ============================================================================
void DamagePlayer(AppContext* app, size_t index) {
    PlayerStatus& status = app->players[index];
    if (!status.IsAlive() || status.invulnerable > 0.0f) return;
    status.hp -= 1;
    status.invulnerable = playerInvulnerableTime;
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

    // The first scene: Kaniksu National Forest
    LoadSceneArt(app, "kaniksu");
    BuildKaniksuLevel(app);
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

    StartMusic(app);


    SDL_ShowWindow(app->window);
    *appstate = app;
    return SDL_APP_CONTINUE;
}

constexpr SDL_FRect StartButtonRect() {
    return {screenWidth * 0.5f - 120.0f, screenHeight - 125.0f, 240.0f, 56.0f};
}

bool IsInsideRect(float x, float y, const SDL_FRect& rect) {
    return x >= rect.x && x <= rect.x + rect.w && y >= rect.y && y <= rect.y + rect.h;
}

void TriggerStart(AppContext* app) {
    if (IsInCharge()) {
        StartNewRun(app);
    } else if (usb::isConnected()) {
        SendStart();
    }
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    auto* app = static_cast<AppContext*>(appstate);

    // Convert mouse and touch positions into our 960x640 game coordinates.
    // This accounts for the black bars SDL adds on screens with a different shape (e.g. wide phones).
    SDL_ConvertEventToRenderCoordinates(app->renderer, event);

    if (app->screen == ScreenState::Start) {
        switch (event->type) {
        case SDL_EVENT_QUIT:
            return SDL_APP_SUCCESS;
        case SDL_EVENT_KEY_DOWN:
            if (event->key.key == SDLK_ESCAPE) {
                return SDL_APP_SUCCESS;
            }
            if (!event->key.repeat && (event->key.key == SDLK_SPACE || event->key.key == SDLK_RETURN)) {
                TriggerStart(app);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event->button.button == SDL_BUTTON_LEFT
                && IsInsideRect(event->button.x, event->button.y, StartButtonRect())) {
                TriggerStart(app);
            }
            break;
        case SDL_EVENT_FINGER_DOWN:
            if (IsInsideRect(event->tfinger.x, event->tfinger.y, StartButtonRect())) {
                TriggerStart(app);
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
                TriggerStart(app);
            }
            break;
        }
        return SDL_APP_CONTINUE;
    }

    switch (event->type) {
    case SDL_EVENT_QUIT:
        return SDL_APP_SUCCESS;

    case SDL_EVENT_KEY_DOWN:
        if (event->key.key == SDLK_ESCAPE) {
            return SDL_APP_SUCCESS;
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
            if (IsInsideCircle(x, y, StickCenter(), stickRadius + 20.0f)) {
                app->draggingStick = true;
                UpdateStick(app, x, y);
            } else if (IsInsideCircle(x, y, AimStickCenter(), stickRadius + 20.0f)
                       && !app->draggingAimStick) {
                app->draggingAimStick = true;
                app->aimTapCandidate = IsInsideCircle(x, y, AimStickCenter(), 20.0f);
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
        if (IsInsideCircle(x, y, StickCenter(), stickRadius + 24.0f) && !app->hasStickFinger) {
            app->hasStickFinger = true;
            app->stickFinger = event->tfinger.fingerID;
            app->draggingStick = true;
            UpdateStick(app, x, y);
        } else if (IsInsideCircle(x, y, AimStickCenter(), stickRadius + 20.0f)
                   && !app->hasAimFinger) {
            app->hasAimFinger = true;
            app->aimFinger = event->tfinger.fingerID;
            app->aimTapCandidate = IsInsideCircle(x, y, AimStickCenter(), 20.0f);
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

// Move enemies and bullets and work out hits. Only the phone in charge calls this.
void UpdateWorld(AppContext* app, float deltaTime) {
    // ---- Players: invulnerability and respawning ----
    for (size_t i = 0; i < app->players.size(); ++i) {
        PlayerStatus& status = app->players[i];
        status.invulnerable = std::max(0.0f, status.invulnerable - deltaTime);
        UpdateAmmo(status, deltaTime);
        if (!status.IsAlive()) {
            status.respawn -= deltaTime;
            if (status.respawn <= 0.0f) {
                status.hp = playerMaxHp;
                status.respawn = 0.0f;
                status.invulnerable = 2.0f; // a moment of safety after coming back
            }
        }
    }

    // ---- Enemies: spawn, wander, bounce off trees/rocks, shoot ----

    // Spawn a new enemy every 1.8 seconds, up to a maximum of 8.
    // Next wave arrives only once the current wave is wiped out.
    if (app->enemies.empty() && app->enemiesSpawned < totalEnemiesLevel1) {
        app->waveTimer -= deltaTime;
        if (app->waveTimer <= 0.0f) {
            for (int i = 0; i < enemiesPerWave && app->enemiesSpawned < totalEnemiesLevel1; ++i) {
                SpawnEnemy(app);
                ++app->enemiesSpawned;
            }
            app->waveTimer = timeBetweenWaves;
        }
    } else if (app->enemies.empty() && app->enemiesSpawned >= totalEnemiesLevel1) {
        app->levelComplete = true; // all 12 dead: show a "Level 1 complete" screen later
    }

    for (Enemy& enemy : app->enemies) {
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
        if (PushOutOfObstacles(app, enemy.position, enemyRadius, &normal)) {
            enemy.direction = normal; // walk away from the tree/rock it bumped into
        }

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
                obstacle.hp -= 1;
                obstacle.hitFlash = hitFlashTime;
                bulletGone[b] = true;
                break;
            }
        }
        if (bulletGone[b]) continue;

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
                    enemy.hp -= 1;
                    enemy.hitFlash = hitFlashTime;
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

void DrawTextCenteredScaled(SDL_Renderer* renderer, float centerX, float y, float scale, const char* text) {
    SDL_SetRenderScale(renderer, scale, scale);
    DrawTextCentered(renderer, centerX / scale, y / scale, text);
    SDL_SetRenderScale(renderer, 1.0f, 1.0f);
}

void DrawStartScreen(AppContext* app) {
    SDL_Renderer* renderer = app->renderer;
    if (app->sceneArt.background) {
        SDL_RenderTexture(renderer, app->sceneArt.background, nullptr, nullptr);
    } else {
        SDL_SetRenderDrawColor(renderer, 38, 52, 32, SDL_ALPHA_OPAQUE);
        SDL_RenderClear(renderer);
    }

    // Dark translucent backdrop for readability
    SDL_SetRenderDrawColor(renderer, 12, 16, 20, 205);
    DrawFilledRect(renderer, 0.0f, 0.0f, screenWidth, screenHeight);

    SDL_SetRenderDrawColor(renderer, 255, 215, 110, SDL_ALPHA_OPAQUE);
    DrawTextCenteredScaled(renderer, screenWidth * 0.5f, 38.0f, 3.0f, "RUBY RIDGE");

    // Leaderboard panel
    constexpr float panelX = 180.0f;
    constexpr float panelY = 105.0f;
    constexpr float panelW = 600.0f;
    constexpr float panelH = 380.0f;
    SDL_SetRenderDrawColor(renderer, 22, 28, 36, 235);
    DrawFilledRect(renderer, panelX, panelY, panelW, panelH);
    SDL_SetRenderDrawColor(renderer, 95, 115, 140, SDL_ALPHA_OPAQUE);
    const SDL_FRect panelBorder{panelX, panelY, panelW, panelH};
    SDL_RenderRect(renderer, &panelBorder);

    SDL_SetRenderDrawColor(renderer, 255, 203, 89, SDL_ALPHA_OPAQUE);
    DrawTextCenteredScaled(renderer, screenWidth * 0.5f, panelY + 18.0f, 1.5f, "LEADERBOARD (TOP 10 LAST SCORES)");

    SDL_SetRenderDrawColor(renderer, 175, 190, 210, SDL_ALPHA_OPAQUE);
    DrawTextCentered(renderer, screenWidth * 0.5f, panelY + 56.0f,
                     "RANK      PLAYER 1 KILLS      PLAYER 2 KILLS      TOTAL");
    SDL_SetRenderDrawColor(renderer, 70, 85, 105, SDL_ALPHA_OPAQUE);
    SDL_RenderLine(renderer, panelX + 24.0f, panelY + 72.0f, panelX + panelW - 24.0f, panelY + 72.0f);

    if (app->leaderboard.empty()) {
        SDL_SetRenderDrawColor(renderer, 160, 170, 185, SDL_ALPHA_OPAQUE);
        DrawTextCentered(renderer, screenWidth * 0.5f, panelY + 190.0f, "NO GAMES COMPLETED YET");
    } else {
        std::vector<ScoreEntry> ranked = app->leaderboard;
        std::stable_sort(ranked.begin(), ranked.end(), [](const ScoreEntry& a, const ScoreEntry& b) {
            return (a.p1Kills + a.p2Kills) > (b.p1Kills + b.p2Kills);
        });
        for (size_t i = 0; i < ranked.size() && i < maxLeaderboardEntries; ++i) {
            const ScoreEntry& entry = ranked[i];
            const int total = entry.p1Kills + entry.p2Kills;
            char row[96];
            SDL_snprintf(row, sizeof(row), "#%2zu            %3d                %3d             %3d",
                         i + 1, entry.p1Kills, entry.p2Kills, total);
            if (i == 0) {
                SDL_SetRenderDrawColor(renderer, 255, 220, 100, SDL_ALPHA_OPAQUE);
            } else {
                SDL_SetRenderDrawColor(renderer, 225, 232, 240, SDL_ALPHA_OPAQUE);
            }
            DrawTextCentered(renderer, screenWidth * 0.5f, panelY + 88.0f + static_cast<float>(i) * 28.0f, row);
        }
    }

    // Start button
    const SDL_FRect button = StartButtonRect();
    SDL_SetRenderDrawColor(renderer, 58, 145, 88, SDL_ALPHA_OPAQUE);
    SDL_RenderFillRect(renderer, &button);
    SDL_SetRenderDrawColor(renderer, 140, 235, 165, SDL_ALPHA_OPAQUE);
    SDL_RenderRect(renderer, &button);
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, SDL_ALPHA_OPAQUE);
    DrawTextCenteredScaled(renderer, button.x + button.w * 0.5f, button.y + 16.0f, 2.0f, "START");

    SDL_SetRenderDrawColor(renderer, 180, 195, 210, SDL_ALPHA_OPAQUE);
    DrawTextCentered(renderer, screenWidth * 0.5f, button.y + button.h + 14.0f,
                     IsInCharge() ? "TAP START OR PRESS SPACE / ENTER" : "TAP START OR WAIT FOR HOST TO START");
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

void DrawAmmoIndicator(SDL_Renderer* renderer, float centerX, float y, const PlayerStatus& status, Uint8 r, Uint8 g, Uint8 b) {
    char text[32];
    SDL_snprintf(text, sizeof(text), "AMMO %d/%d", status.ammo, playerAmmoCapacity);
    SDL_SetRenderDrawColor(renderer, r, g, b, SDL_ALPHA_OPAQUE);
    DrawTextCentered(renderer, centerX, y, text);
}

// Host player always uses the "player" sprites, guest player the "player2" sprites, on both screens.
const std::array<std::array<SDL_Texture*, 4>, 4>& FramesFor(const AppContext* app, uint8_t owner) {
    return owner == ownerHostPlayer ? app->playerFrames : app->player2Frames;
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
        if (enemy.hp < enemyMaxHp) {
            const float barY = enemy.position.y - (texture ? enemyDrawHeight * 0.5f : enemyRadius) - 8.0f;
            DrawHealthBar(renderer, {enemy.position.x, barY}, 26.0f,
                          static_cast<float>(enemy.hp) / enemyMaxHp, 235, 80, 70);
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
            SDL_RenderTexture(renderer, playerTexture, nullptr, &playerRect);
        } else {
            SDL_SetRenderDrawColor(renderer, 90, 190, 255, SDL_ALPHA_OPAQUE); // no sprite: plain blue square
            DrawFilledRect(renderer, app->player.x - playerSize * 0.5f,
                           app->player.y - playerSize * 0.5f, playerSize, playerSize);
        }
    }
    if (me.IsAlive() && BlinkVisible(me)) {
        DrawWeapon(renderer, MyOwnerId() == ownerGuestPlayer ? app->shotgunTexture : app->rifleTexture,
                   app->player, app->aimDirection);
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
                SDL_RenderTexture(renderer, texture, nullptr, &rect);
            } else {
                SDL_SetRenderDrawColor(renderer, 110, 230, 120, SDL_ALPHA_OPAQUE);
                DrawFilledRect(renderer, app->remotePlayer.x - playerSize * 0.5f,
                               app->remotePlayer.y - playerSize * 0.5f, playerSize, playerSize);
            }
        }
        if (partner.IsAlive() && BlinkVisible(partner)) {
            DrawWeapon(renderer, partnerId == ownerGuestPlayer ? app->shotgunTexture : app->rifleTexture,
                       app->remotePlayer, app->remoteAim);
        }
    }
    

    // HUD: local ammo and kills sit below health; partner status follows below it.
    DrawHearts(renderer, screenWidth - 10.0f, 10.0f, me, 230, 60, 60);
    DrawAmmoIndicator(renderer, screenWidth - 55.0f, 28.0f, me, 255, 203, 89);
    {
        char killText[32];
        SDL_snprintf(killText, sizeof(killText), "P%d KILLS %d", MyOwnerId() + 1, me.kills);
        SDL_SetRenderDrawColor(renderer, 255, 220, 140, SDL_ALPHA_OPAQUE);
        DrawTextCentered(renderer, screenWidth - 55.0f, 40.0f, killText);
    }
    if (HasRemotePlayer(app)) {
        DrawHearts(renderer, screenWidth - 10.0f, 58.0f, partner, 110, 230, 120);
        DrawAmmoIndicator(renderer, screenWidth - 55.0f, 76.0f, partner, 150, 240, 160);
        char killText[32];
        SDL_snprintf(killText, sizeof(killText), "P%d KILLS %d", partnerId + 1, partner.kills);
        SDL_SetRenderDrawColor(renderer, 150, 240, 160, SDL_ALPHA_OPAQUE);
        DrawTextCentered(renderer, screenWidth - 55.0f, 88.0f, killText);
    }
    if (!me.IsAlive()) {
        char text[64];
        SDL_snprintf(text, sizeof(text), "KNOCKED OUT - back in %d", static_cast<int>(std::ceil(me.respawn)));
        SDL_SetRenderDrawColor(renderer, 255, 230, 230, 255);
        DrawTextCentered(renderer, screenWidth * 0.5f, screenHeight * 0.5f - 60.0f, text);
    }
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

SDL_AppResult SDL_AppIterate(void* appstate) {
    auto* app = static_cast<AppContext*>(appstate);
    const Uint64 now = SDL_GetTicks();
    const float deltaTime = std::min(static_cast<float>(now - app->previousFrameTime) / 1000.0f, 0.05f);
    app->previousFrameTime = now;

    if (app->screen == ScreenState::Start) {
        SendMyPlayer(app);
        ProcessIncomingMessages(app);
        if (IsInCharge() && usb::isConnected()) {
            SendSnapshot(app);
        }
        DrawStartScreen(app);
        DrawUsbDiagnostics(app);
        SDL_RenderPresent(app->renderer);
        return SDL_APP_CONTINUE;
    }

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

    const bool iAmAlive = app->players[MyOwnerId()].IsAlive(); // knocked-out players can't move or shoot

    const float movementLength = Length(movement);
    if (iAmAlive && movementLength > 0.12f) {
        const Vector2 direction = Normalized(movement);
        app->player.x += direction.x * playerSpeed * deltaTime;
        app->player.y += direction.y * playerSpeed * deltaTime;
    }
    UpdatePlayerAnimation(app, iAmAlive ? movement : Vector2{}, deltaTime); // pick facing + walk frame for the sprite

    app->player.x = std::clamp(app->player.x, playerSize * 0.5f, screenWidth - playerSize * 0.5f);
    app->player.y = std::clamp(app->player.y, playerSize * 0.5f, screenHeight - playerSize * 0.5f);
    PushOutOfObstacles(app, app->player, playerHitRadius); // can't walk through trees and rocks

    if (app->shootRequested) {
        if (!iAmAlive) {
            // no shooting while knocked out
        } else if (ConsumeAmmo(app, MyOwnerId())) {
            if (IsInCharge()) {
                FirePlayerWeapon(app, app->player, app->aimDirection, MyOwnerId());
            } else {
                SendFire(app); // the host creates our bullet and it comes back in the next snapshot
            }
        }
        app->shootRequested = false;
    }

    // Swap player positions with the other phone, and read whatever it sent us.
    SendMyPlayer(app);
    ProcessIncomingMessages(app);

    // From here down to the drawing, only the phone in charge updates the world.
    // The guest just draws the latest snapshot from the host.
    if (IsInCharge()) {
        UpdateWorld(app, deltaTime);
        if (app->levelComplete && !app->scoreRecorded) {
            RecordLeaderboardScore(app, app->players[ownerHostPlayer].kills, app->players[ownerGuestPlayer].kills);
            app->scoreRecorded = true;
            app->screen = ScreenState::Start;
        }
        if (usb::isConnected()) {
            SendSnapshot(app);
        }
    }
    if (app->screen == ScreenState::Start) {
        DrawStartScreen(app);
        DrawUsbDiagnostics(app);
        SDL_RenderPresent(app->renderer);
        return SDL_APP_CONTINUE;
    }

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

    DrawWorld(app);
    DrawUsbDiagnostics(app);

    // Left joystick moves; the right joystick aims and fires, with a center tap for auto-aim.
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
        if (app->music) {
            MIX_DestroyAudio(app->music);
        }
        MIX_Quit();
        FreeSceneArt(app->sceneArt);
        DestroySpriteFrames(app->playerFrames);
        DestroySpriteFrames(app->player2Frames);
        DestroySpriteFrames(app->enemyFrames);
        if (app->rifleTexture) SDL_DestroyTexture(app->rifleTexture);
        if (app->shotgunTexture) SDL_DestroyTexture(app->shotgunTexture);
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        delete app;
    }
    SDL_Quit();
}
