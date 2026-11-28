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
#include <random>
#include <string>
#include <vector>

#include "usb_link.h"

namespace {
constexpr int screenWidth = 960;
constexpr int screenHeight = 640;
constexpr float playerSize = 28.0f;
constexpr float playerSpeed = 260.0f;
constexpr float bulletSpeed = 460.0f;
constexpr float stickRadius = 62.0f;
constexpr float stickDeadZone = 8.0f;
constexpr float shootButtonRadius = 42.0f;
constexpr float enemyRadius = 16.0f;
constexpr float fireInterval = 0.22f;
constexpr float playerAnimationFrameTime = 0.12f;
constexpr float playerDrawWidth = 46.0f;
constexpr float playerDrawHeight = 68.0f;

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

// Who fired a bullet. Enemies will get their own owner when they start shooting back.
constexpr uint8_t ownerHostPlayer = 0;  // the player on the USB host phone (or single player)
constexpr uint8_t ownerGuestPlayer = 1; // the player on the other phone

struct Bullet {
    Vector2 position;
    Vector2 direction;
    uint8_t owner = ownerHostPlayer;
};

struct Enemy {
    Vector2 position;
    Vector2 direction;
    float speed = 70.0f;
    float timeToTurn = 0.0f;
    Facing facing = Facing::Down;
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
};

struct AppContext {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Gamepad* gamepad = nullptr;
    std::array<std::array<SDL_Texture*, 4>, 4> playerFrames{};
    std::array<std::array<SDL_Texture*, 4>, 4> player2Frames{};
    std::array<std::array<SDL_Texture*, 4>, 4> enemyFrames{};
    Facing facing = Facing::Down;
    size_t animationFrame = 0;
    float animationTimer = 0.0f;
    Vector2 player{screenWidth * 0.5f, screenHeight * 0.5f};
    Vector2 aimDirection{1.0f, 0.0f};
    Vector2 stickInput{};
    std::vector<Bullet> bullets;
    std::vector<Enemy> enemies;
    std::mt19937 randomEngine{std::random_device{}()};
    Uint64 previousFrameTime = 0;
    float enemySpawnTimer = 0.0f;
    float fireTimer = 0.0f;
    SDL_FingerID stickFinger = 0;
    SDL_FingerID shootFinger = 0;
    bool draggingStick = false;
    bool hasStickFinger = false;
    bool hasShootFinger = false;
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
    Vector2 remoteAnimationPosition{};
    Facing remoteFacing = Facing::Down;
    size_t remoteAnimationFrame = 0;
    float remoteAnimationTimer = 0.0f;
    bool remoteAnimationKnown = false;
    Uint64 lastRemoteTime = 0;
    std::vector<uint8_t> receiveBuffer;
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

// ============================================================================
// USB messages
//
// Every message is: [type: 1 byte][payload length: 2 bytes][payload]
//
//   Player   (both ways)     my x, y, aimX, aimY
//   Fire     (guest -> host) "I pressed shoot": x, y, aimX, aimY
//   Snapshot (host -> guest) every enemy and bullet, so the guest draws exactly what the host has
//
// The host is in charge: only it moves enemies and bullets and decides hits.
// That way both screens always agree (important later for enemy bullets and lives).
// ============================================================================
enum MessageType : uint8_t {
    messagePlayer = 1,
    messageFire = 2,
    messageSnapshot = 3,
};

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
    message.reserve(3 + payload.bytes.size());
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
    SendMessage(messagePlayer, w);
}

void SendFire(const AppContext* app) {
    MessageWriter w;
    w.Vec(app->player);
    w.Vec(app->aimDirection);
    SendMessage(messageFire, w);
}

void SendSnapshot(const AppContext* app) {
    MessageWriter w;
    const size_t enemyCount = std::min(app->enemies.size(), maxSnapshotEnemies);
    w.U16(static_cast<uint16_t>(enemyCount));
    for (size_t i = 0; i < enemyCount; ++i) {
        w.Vec(app->enemies[i].position);
        w.Vec(app->enemies[i].direction);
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
        }
    } else if (type == messageFire && IsInCharge()) {
        // The guest pressed shoot: the host creates the bullet.
        const Vector2 position = r.Vec();
        const Vector2 aim = r.Vec();
        if (r.ok) {
            FireBullet(app, position, aim, ownerGuestPlayer);
        }
    } else if (type == messageSnapshot && !IsInCharge()) {
        // The host's view of the world replaces ours.
        std::vector<Enemy> enemies(r.U16());
        for (Enemy& enemy : enemies) {
            enemy.position = r.Vec();
            enemy.direction = r.Vec();
        }
        std::vector<Bullet> bullets(r.U16());
        for (Bullet& bullet : bullets) {
            bullet.position = r.Vec();
            bullet.direction = r.Vec();
            bullet.owner = r.U8();
        }
        if (r.ok) {
            app->enemies = std::move(enemies);
            app->bullets = std::move(bullets);
        }
    }
    // Unknown message types are skipped, so newer builds can add messages safely.
}

void ProcessIncomingMessages(AppContext* app) {
    std::vector<uint8_t> incoming = usb::takeIncoming();
    std::vector<uint8_t>& buffer = app->receiveBuffer;
    buffer.insert(buffer.end(), incoming.begin(), incoming.end());

    // USB can split or merge messages, so collect bytes and pull out whole messages.
    size_t offset = 0;
    while (buffer.size() - offset >= 3) {
        const uint8_t type = buffer[offset];
        const size_t length = buffer[offset + 1] | (buffer[offset + 2] << 8);
        if (buffer.size() - offset - 3 < length) {
            break; // rest of this message hasn't arrived yet
        }
        MessageReader reader{buffer.data() + offset + 3, length};
        HandleMessage(app, type, reader);
        offset += 3 + length;
    }
    buffer.erase(buffer.begin(), buffer.begin() + offset);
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

Vector2 ShootButtonCenter() {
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

void SpawnEnemy(AppContext* app) {
    const int side = std::uniform_int_distribution<int>(0, 3)(app->randomEngine);
    Vector2 position;
    if (side == 0) position = {enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
    if (side == 1) position = {screenWidth - enemyRadius, RandomFloat(app, enemyRadius, screenHeight - enemyRadius)};
    if (side == 2) position = {RandomFloat(app, enemyRadius, screenWidth - enemyRadius), enemyRadius};
    if (side == 3) position = {RandomFloat(app, enemyRadius, screenWidth - enemyRadius), screenHeight - enemyRadius};

    const float angle = RandomFloat(app, 0.0f, 6.2831853f);
    app->enemies.push_back({position, {std::cos(angle), std::sin(angle)},
                            RandomFloat(app, 45.0f, 95.0f), RandomFloat(app, 0.5f, 1.8f)});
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
    app->window = SDL_CreateWindow("My SDL Game", screenWidth, screenHeight,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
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

    app->previousFrameTime = SDL_GetTicks();
    for (int i = 0; i < 3; ++i) {
        SpawnEnemy(app);
    }
    SDL_ShowWindow(app->window);
    *appstate = app;
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
    auto* app = static_cast<AppContext*>(appstate);

    // Convert mouse and touch positions into our 960x640 game coordinates.
    // This accounts for the black bars SDL adds on screens with a different shape (e.g. wide phones).
    SDL_ConvertEventToRenderCoordinates(app->renderer, event);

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
            } else if (IsInsideCircle(x, y, ShootButtonCenter(), shootButtonRadius + 12.0f)) {
                app->shootHeld = true;
            }
        }
        break;

    case SDL_EVENT_MOUSE_MOTION:
        if (app->draggingStick) {
            UpdateStick(app, event->motion.x, event->motion.y);
        }
        break;

    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == SDL_BUTTON_LEFT) {
            app->draggingStick = false;
            app->stickInput = {};
            app->shootHeld = false;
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
        } else if (IsInsideCircle(x, y, ShootButtonCenter(), shootButtonRadius + 18.0f)) {
            app->hasShootFinger = true;
            app->shootFinger = event->tfinger.fingerID;
            app->shootHeld = true;
        }
        break;
    }

    case SDL_EVENT_FINGER_MOTION:
        if (app->hasStickFinger && event->tfinger.fingerID == app->stickFinger) {
            UpdateStick(app, event->tfinger.x, event->tfinger.y);
        }
        break;

    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        if (app->hasStickFinger && event->tfinger.fingerID == app->stickFinger) {
            app->hasStickFinger = false;
            app->draggingStick = false;
            app->stickInput = {};
        }
        if (app->hasShootFinger && event->tfinger.fingerID == app->shootFinger) {
            app->hasShootFinger = false;
            app->shootHeld = false;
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
    app->enemySpawnTimer -= deltaTime;
    if (app->enemySpawnTimer <= 0.0f && app->enemies.size() < 8) {
        SpawnEnemy(app);
        app->enemySpawnTimer = 1.8f;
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
    }

    for (Bullet& bullet : app->bullets) {
        bullet.position.x += bullet.direction.x * bulletSpeed * deltaTime;
        bullet.position.y += bullet.direction.y * bulletSpeed * deltaTime;
    }

    for (size_t bulletIndex = 0; bulletIndex < app->bullets.size();) {
        bool hit = false;
        for (size_t enemyIndex = 0; enemyIndex < app->enemies.size(); ++enemyIndex) {
            const float dx = app->bullets[bulletIndex].position.x - app->enemies[enemyIndex].position.x;
            const float dy = app->bullets[bulletIndex].position.y - app->enemies[enemyIndex].position.y;
            const float hitRadius = enemyRadius + 9.0f;
            if (dx * dx + dy * dy <= hitRadius * hitRadius) {
                app->enemies.erase(app->enemies.begin() + enemyIndex);
                app->bullets.erase(app->bullets.begin() + bulletIndex);
                hit = true;
                break;
            }
        }
        if (!hit) {
            ++bulletIndex;
        }
    }

    std::erase_if(app->bullets, [](const Bullet& bullet) {
        return bullet.position.x < -12.0f || bullet.position.x > screenWidth + 12.0f
            || bullet.position.y < -12.0f || bullet.position.y > screenHeight + 12.0f;
    });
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
    const bool shouldShoot = app->shootHeld || keyboardShoot || gamepadShoot;
    if (shouldShoot) {
        app->fireTimer -= deltaTime;
        if (app->fireTimer <= 0.0f) {
            app->shootRequested = true;
            app->fireTimer = fireInterval;
        }
    } else {
        app->fireTimer = 0.0f;
    }

    const float movementLength = Length(movement);
    if (movementLength > 0.12f) {
        const Vector2 direction = Normalized(movement);
        app->player.x += direction.x * playerSpeed * deltaTime;
        app->player.y += direction.y * playerSpeed * deltaTime;
        app->aimDirection = direction;
    }
    UpdatePlayerAnimation(app, movement, deltaTime); // pick facing + walk frame for the sprite

    app->player.x = std::clamp(app->player.x, playerSize * 0.5f, screenWidth - playerSize * 0.5f);
    app->player.y = std::clamp(app->player.y, playerSize * 0.5f, screenHeight - playerSize * 0.5f);

    if (app->shootRequested) {
        if (IsInCharge()) {
            FireBullet(app, app->player, app->aimDirection, MyOwnerId());
        } else {
            SendFire(app); // the host creates our bullet and it comes back in the next snapshot
        }
        app->shootRequested = false;
    }

    // Swap player positions with the other phone, and read whatever it sent us.
    SendMyPlayer(app);
    ProcessIncomingMessages(app);

    // The remote player's position packets drive its walk cycle and facing.
    if (HasRemotePlayer(app)) {
        if (app->remoteAnimationKnown) {
            const Vector2 moved{app->remotePlayer.x - app->remoteAnimationPosition.x,
                               app->remotePlayer.y - app->remoteAnimationPosition.y};
            if (Length(moved) > 0.12f) {
                if (std::abs(moved.x) > std::abs(moved.y)) {
                    app->remoteFacing = moved.x < 0.0f ? Facing::Left : Facing::Right;
                } else {
                    app->remoteFacing = moved.y < 0.0f ? Facing::Up : Facing::Down;
                }
                app->remoteAnimationTimer += deltaTime;
                while (app->remoteAnimationTimer >= playerAnimationFrameTime) {
                    app->remoteAnimationTimer -= playerAnimationFrameTime;
                    app->remoteAnimationFrame = (app->remoteAnimationFrame + 1) % 4;
                }
            } else {
                app->remoteAnimationFrame = 0;
                app->remoteAnimationTimer = 0.0f;
                if (std::abs(app->remoteAim.x) > std::abs(app->remoteAim.y)) {
                    app->remoteFacing = app->remoteAim.x < 0.0f ? Facing::Left : Facing::Right;
                } else if (std::abs(app->remoteAim.y) > 0.0001f) {
                    app->remoteFacing = app->remoteAim.y < 0.0f ? Facing::Up : Facing::Down;
                }
            }
        }
        app->remoteAnimationPosition = app->remotePlayer;
        app->remoteAnimationKnown = true;
    } else {
        app->remoteAnimationKnown = false;
        app->remoteAnimationFrame = 0;
        app->remoteAnimationTimer = 0.0f;
    }

    // From here down to the drawing, only the phone in charge updates the world.
    // The guest just draws the latest snapshot from the host.
    if (IsInCharge()) {
        UpdateWorld(app, deltaTime);
        if (usb::isConnected()) {
            SendSnapshot(app);
        }
    }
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

    SDL_SetRenderDrawColor(app->renderer, 20, 24, 35, SDL_ALPHA_OPAQUE);
    SDL_RenderClear(app->renderer);

    // Draw bullets as small bright squares: mine yellow, the other player's green.
    for (const Bullet& bullet : app->bullets) {
        if (bullet.owner == MyOwnerId()) {
            SDL_SetRenderDrawColor(app->renderer, 255, 220, 90, SDL_ALPHA_OPAQUE);
        } else {
            SDL_SetRenderDrawColor(app->renderer, 150, 240, 160, SDL_ALPHA_OPAQUE);
        }
        DrawFilledRect(app->renderer, bullet.position.x - 4.0f, bullet.position.y - 4.0f, 8.0f, 8.0f);
    }

    // Render only the enemy animation; the old red circle is a collision hitbox, not artwork.
    for (const Enemy& enemy : app->enemies) {
        const size_t direction = static_cast<size_t>(enemy.facing);
        SDL_Texture* texture = app->enemyFrames[direction][enemy.animationFrame];
        if (texture) {
            constexpr float enemyDrawWidth = 42.0f;
            constexpr float enemyDrawHeight = 62.0f;
            const SDL_FRect rect{enemy.position.x - enemyDrawWidth * 0.5f,
                                 enemy.position.y - enemyDrawHeight * 0.5f,
                                 enemyDrawWidth, enemyDrawHeight};
            SDL_RenderTexture(app->renderer, texture, nullptr, &rect);
        }
    }

    // The four numbered player frames loop while moving; frame 1 is used while idle.
    const size_t facingIndex = static_cast<size_t>(app->facing);
    SDL_Texture* playerTexture = app->playerFrames[facingIndex][app->animationFrame];
    const SDL_FRect playerRect{app->player.x - playerDrawWidth * 0.5f,
                               app->player.y - playerDrawHeight * 0.5f,
                               playerDrawWidth, playerDrawHeight};
    if (playerTexture) {
        SDL_RenderTexture(app->renderer, playerTexture, nullptr, &playerRect);
    }

    // Draw the other phone's directional sprite without the old green square or aim line.
    if (HasRemotePlayer(app)) {
        const size_t direction = static_cast<size_t>(app->remoteFacing);
        SDL_Texture* texture = app->player2Frames[direction][app->remoteAnimationFrame];
        if (texture) {
            const SDL_FRect rect{app->remotePlayer.x - playerDrawWidth * 0.5f,
                                 app->remotePlayer.y - playerDrawHeight * 0.5f,
                                 playerDrawWidth, playerDrawHeight};
            SDL_RenderTexture(app->renderer, texture, nullptr, &rect);
        }
    }

    // USB status in the top-left corner.
    SDL_SetRenderDrawColor(app->renderer, 200, 210, 230, SDL_ALPHA_OPAQUE);
    SDL_RenderDebugText(app->renderer, 10.0f, 10.0f, usb::status().c_str());

    // Draw a simple on-screen joystick and shoot button for mouse or touch-style input.
    const Vector2 stickCenter = StickCenter();
    SDL_SetRenderDrawColor(app->renderer, 70, 80, 100, SDL_ALPHA_OPAQUE);
    DrawCircle(app->renderer, stickCenter, stickRadius);
    SDL_SetRenderDrawColor(app->renderer, 135, 150, 180, SDL_ALPHA_OPAQUE);
    const Vector2 stickKnob{stickCenter.x + app->stickInput.x * stickRadius,
                            stickCenter.y + app->stickInput.y * stickRadius};
    DrawCircle(app->renderer, stickKnob, 23.0f);

    SDL_SetRenderDrawColor(app->renderer, 220, 95, 85, SDL_ALPHA_OPAQUE);
    DrawCircle(app->renderer, ShootButtonCenter(), shootButtonRadius);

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
        DestroySpriteFrames(app->playerFrames);
        DestroySpriteFrames(app->player2Frames);
        DestroySpriteFrames(app->enemyFrames);
        SDL_DestroyRenderer(app->renderer);
        SDL_DestroyWindow(app->window);
        delete app;
    }
    SDL_Quit();
}
