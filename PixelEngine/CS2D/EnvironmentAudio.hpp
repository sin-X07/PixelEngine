#pragma once
#include "CS2DWorld.hpp"
#include "../Core/IAudioSink.hpp"
#include <string_view>

// Named Tiled regions provide a stable, artist-editable acoustic map even
// where the visual background consists of a single AI-painted image layer.
// Unnamed ground uses the map's default, never a collision/visibility guess.
namespace EnvironmentAudio {
struct Sample {
    FootstepSurface surface = FootstepSurface::Stone;
    AmbientProfile profile = AmbientProfile::StoneTown;
    bool enclosed = false;
};

inline bool OneOf(std::string_view name, std::string_view list) {
    for (size_t begin = 0; begin < list.size();) {
        size_t end = list.find('|', begin);
        if (end == std::string_view::npos) end = list.size();
        if (name == list.substr(begin, end - begin)) return true;
        begin = end + 1;
    }
    return false;
}

inline Sample Describe(std::string_view background, std::string_view area) {
    using S = FootstepSurface;
    using A = AmbientProfile;
    Sample out{};
    auto has = [&](std::string_view id) { return background.find(id) != std::string_view::npos; };
    auto is = [&](std::string_view names) { return OneOf(area, names); };

    if (has("ancient_ruins")) {
        out.profile = A::Green;
        out.enclosed = is("Sewer|Cave|Temple|Donut|A_Hall|B_Connection|VIP");
        if (is("Outside_B|Outside_A|Mid_Pit|Back_Alley|Ramp")) out.surface = S::Dirt;
        if (is("Sewer")) out.surface = S::Water;
        if (is("Mid_Pit|Back_Alley|Outside_B")) out.surface = S::Gravel;
    } else if (has("dust_2")) {
        out.profile = A::Dry;
        out.surface = S::Dirt;
        out.enclosed = is("Tunnel|Upper|Lower|Long_Door|CT_Spawn|Stairs|Short_Stairs");
        if (out.enclosed || is("A_Site|B_Site|Ramp|Cat|Short|Window|Xbox")) out.surface = S::Stone;
        if (is("Outside_Tunnel|Outside|Pit|Side_Pit|T_Spawn|Suicide|Outside_Long")) out.surface = S::Sand;
    } else if (has("mirage")) {
        out.profile = A::Dry;
        out.enclosed = is("Marcket|Market_Window|Market_door|B_Apts|Kitchen|Underpass|TV_Room|Lader_Room|Window|Palace|Conn");
        if (is("Mid|Top_Mid|T_Spawn|CT_Spawn|Ramp|B_Plant")) out.surface = S::Dirt;
        if (is("B_Apts|TV_Room|Palace|Bulcony")) out.surface = S::Wood;
        if (is("Kitchen|Marcket|Market_Window|Market_door")) out.surface = S::Tile;
        if (is("T_Spawn|Ramp|B_Plant")) out.surface = S::Sand;
    } else if (has("inferno")) {
        out.enclosed = is("Church|Library|Apartments|Halls|Kitchen|Boiler|Underpass|Mexico|Arch|CT_Arch");
        if (is("Garden|Logs|Graveyard|Pit|Mini_Pit|Sandbags")) out.surface = S::Dirt;
        if (is("Apartments|Halls|Balcony|Boiler")) out.surface = S::Wood;
        if (is("Garden|Graveyard")) out.surface = S::Grass;
        if (is("Kitchen|Church")) out.surface = S::Tile;
        if (is("Construction|Ruins")) out.surface = S::Gravel;
    } else if (has("cache")) {
        out.profile = A::Industrial;
        out.enclosed = is("Squeaky|Door_Hall|Lockers|A_Lobby|Warehouse|Garage|Vents|Checkers|B_Hall|Heaven|B_Main|Sun_Room|Toxic");
        if (is("Vents|Heaven|Highway|Boost|Garage")) out.surface = S::Metal;
        if (is("Tree|Sandbags|Outside_B|Spawn_Corner")) out.surface = S::Dirt;
        if (is("Outside_B|Spawn_Corner")) out.surface = S::Gravel;
        if (is("Checkers|Lockers")) out.surface = S::Tile;
    } else if (has("cobblestone")) {
        out.enclosed = is("Tower|Stable|B_Halls|A_Arch|B_Arch|Drop|Connector|Electric|Window|Silo");
        if (is("Stable|Cliff|Tree|Rock|Broken_Wall")) out.surface = S::Dirt;
        if (is("Tree|Upper_Court|A_Courtyard")) out.surface = S::Grass;
        if (is("Bridge|Platform|Stable")) out.surface = S::Wood;
        if (is("Rock|Cliff|Broken_Wall")) out.surface = S::Gravel;
    } else if (has("reactor")) {
        out.profile = A::Industrial;
        out.enclosed = is("Squeaky|Cooling|Control|Pumps|Garage|Supply|Switch|A_Main|B_Main|Coolant|Lobby|Storage|Locks|Intake|Sluice|Airlock|Transit|Hut|Dispatch|Switch_Door|Coolant_Bend");
        if (is("Cooling|Pumps|Switch|Coolant|Intake|Sluice|Airlock|Transit|A_Silo|B_Silo|Coolant_Bend")) out.surface = S::Metal;
        if (is("Yard|West_Yard")) out.surface = S::Dirt;
        if (is("Control|Lobby|Dispatch")) out.surface = S::Tile;
        if (is("West_Yard")) out.surface = S::Gravel;
    } else if (has("riverside")) {
        out.profile = A::Green;
        out.enclosed = is("Canal_Tunnel|Arcade|Kiosk|Pump|Drain|Depot|Museum|Underpass|Connector");
        if (is("Park_Long|Garden_Short|Park|Garden|A_Park|Playground|Park_Bend")) out.surface = S::Grass;
        if (is("Bank|Sandbags")) out.surface = S::Dirt;
        if (is("Water|Canal|Drain|Canal_Tunnel")) out.surface = S::Water;
        if (is("Museum|Arcade")) out.surface = S::Tile;
        if (is("Piers|Bridge")) out.surface = S::Wood;
    } else if (has("freight")) {
        out.profile = A::Industrial;
        out.surface = S::Dirt;
        out.enclosed = is("Service_Hall|Station|Depot|Shed|Workshop|Boiler|Office|Hall|Service|Boxcar|Popdog");
        if (out.enclosed) out.surface = S::Stone;
        if (is("Signal|Switch|Siding|Gantry|Red_Car|Blue_Car|Yellow_Car|Boxcar|Popdog")) out.surface = S::Metal;
        if (is("Outer_Track|Inner_Track|Rear_Track|Junction")) out.surface = S::Gravel;
        if (is("Office|Station")) out.surface = S::Tile;
    }
    return out;
}

inline Sample At(const CS2DWorld& world, float x, float y) {
    return Describe(world.GetBackgroundImagePath(), world.FindAreaAt(x, y));
}
} // namespace EnvironmentAudio
