// The lunar cycle. See Moons.h for why this is pure arithmetic on a Date, and
// for how Moons and Stars - Sky Overhaul is followed when it is installed.

#include "Moons.h"

#include <Windows.h>

#include <fstream>
#include <map>

#include "Localization.h"
#include "Settings.h"

namespace {
    using Moons::Body;
    using Moons::Phase;
    using Moons::Schedule;

    // Cached names, filled on first use and dropped by RefreshNames().
    std::array<std::string, Moons::kPhaseCount> g_phaseNames{};
    std::array<std::array<std::string, Moons::kPhaseCount>, Moons::kBodyCount> g_labelledNames{};

    Moons::Source g_source = Moons::Source::kVanilla;

    // The vanilla timetable, shared by both moons. Valid before Load() runs,
    // so a menu built unusually early still has something sane to draw.
    Schedule g_vanilla{
        { Phase::kFull, Phase::kWaningGibbous, Phase::kWaningQuarter, Phase::kWaningCrescent,
          Phase::kNew, Phase::kWaxingCrescent, Phase::kWaxingQuarter, Phase::kWaxingGibbous },
        3, 24
    };

    // Moons and Stars' per-moon timetables. Only meaningful when g_source says
    // so.
    std::array<Schedule, Moons::kBodyCount> g_mas{};

    // --- Moons and Stars -----------------------------------------------------
    //
    // po3_MoonMod.dll has no API. What it does have is a deterministic phase
    // rule and a plain INI, both of which are public (MIT source on GitHub,
    // powerof3/MoonMod). Its whole phase logic is one line:
    //
    //     phase = (uint32)GameDaysPassed % (paths.size() * phaseLength) / phaseLength
    //
    // evaluated per moon, where `paths` is that moon's list of texture files.
    // So reading the same INI and applying the same line reproduces exactly
    // what the sky will show -- on any date, not just tonight.

    constexpr auto kMoonsAndStarsDll = L"po3_MoonMod.dll";

    // Relative to the game folder, which is the process's working directory --
    // the same path the plugin itself opens, so MO2's virtual file system hands
    // both of us the same file.
    constexpr auto kMoonsAndStarsIni = "Data/SKSE/Plugins/po3_MoonMod.ini";

    std::string Lower(std::string_view a_text) {
        std::string out(a_text);
        std::ranges::transform(out, out.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }

    std::string_view Trim(std::string_view a_text) {
        constexpr auto kSpace = " \t\r\n";
        const auto     first = a_text.find_first_not_of(kSpace);
        if (first == std::string_view::npos) {
            return {};
        }
        const auto last = a_text.find_last_not_of(kSpace);
        return a_text.substr(first, last - first + 1);
    }

    // section -> key -> every value, in file order. Both lower-cased.
    //
    // Hand-rolled rather than GetPrivateProfileString because the phase list is
    // a MULTI-KEY -- the same "sPhasePath" line repeated once per texture --
    // and the Windows API only ever returns the first. Order matters too: the
    // list IS the cycle.
    using IniValues = std::map<std::string, std::map<std::string, std::vector<std::string>>>;

    std::optional<IniValues> ReadIni(const char* a_path) {
        std::ifstream file(a_path, std::ios::binary);
        if (!file) {
            return std::nullopt;
        }

        IniValues   values;
        std::string section;
        std::string line;
        bool        firstLine = true;

        while (std::getline(file, line)) {
            std::string_view view = line;

            // SimpleIni writes a UTF-8 BOM, and the shipped file has one.
            if (firstLine && view.starts_with("\xEF\xBB\xBF")) {
                view.remove_prefix(3);
            }
            firstLine = false;

            view = Trim(view);
            if (view.empty() || view.front() == ';' || view.front() == '#') {
                continue;
            }

            if (view.front() == '[') {
                const auto close = view.find(']');
                section = Lower(Trim(view.substr(1, close == std::string_view::npos
                                                        ? std::string_view::npos
                                                        : close - 1)));
                continue;
            }

            const auto equals = view.find('=');
            if (equals == std::string_view::npos) {
                continue;
            }

            values[section][Lower(Trim(view.substr(0, equals)))].emplace_back(
                Trim(view.substr(equals + 1)));
        }

        return values;
    }

    // The values under the first of `a_keys` that is present.
    //
    // The keys were renamed in Moons and Stars 2.1 ("Phase Path" became
    // "sPhasePath", and so on). Both are accepted so either version is
    // followed -- 2.1 upgrades an old file on startup, but 2.0.x never will.
    const std::vector<std::string>* Find(const IniValues& a_ini, std::string_view a_section,
                                         std::initializer_list<std::string_view> a_keys) {
        const auto section = a_ini.find(std::string(a_section));
        if (section == a_ini.end()) {
            return nullptr;
        }
        for (const auto key : a_keys) {
            const auto it = section->second.find(std::string(key));
            if (it != section->second.end() && !it->second.empty()) {
                return std::addressof(it->second);
            }
        }
        return nullptr;
    }

    // Which phase a texture path shows.
    //
    // Moons and Stars selects TEXTURES, not phases; the calendar needs the
    // phase. The stock files are named for it (masser_three_wan.dds is waning
    // gibbous), so the name is read first. A custom texture with some other
    // name falls back to its place in the list, spread evenly over the eight
    // phases -- right for any list that runs full -> new -> full, which is the
    // order the plugin's own INI asks for.
    Phase PhaseOfTexture(std::string_view a_path, std::size_t a_index, std::size_t a_count) {
        // Just the file stem: a folder called "New Moons" must not read as new.
        auto stem = Lower(a_path);
        if (const auto slash = stem.find_last_of("/\\"); slash != std::string::npos) {
            stem.erase(0, slash + 1);
        }
        if (const auto dot = stem.rfind('.'); dot != std::string::npos) {
            stem.erase(dot);
        }

        static constexpr std::pair<std::string_view, Phase> kSuffixes[] = {
            { "three_wan", Phase::kWaningGibbous },  { "half_wan", Phase::kWaningQuarter },
            { "one_wan", Phase::kWaningCrescent },   { "three_wax", Phase::kWaxingGibbous },
            { "half_wax", Phase::kWaxingQuarter },   { "one_wax", Phase::kWaxingCrescent },
            { "full", Phase::kFull },                { "new", Phase::kNew },
        };
        for (const auto& [suffix, phase] : kSuffixes) {
            if (stem.ends_with(suffix)) {
                return phase;
            }
        }

        const auto slot = static_cast<int>(
            std::lround(static_cast<double>(a_index) * Moons::kPhaseCount /
                        static_cast<double>(std::max<std::size_t>(a_count, 1))));
        logger::info("moons: texture '{}' has no phase in its name; placing it by position", a_path);
        return static_cast<Phase>(slot % Moons::kPhaseCount);
    }

    // One moon's section of po3_MoonMod.ini, or nothing if it would leave the
    // plugin using vanilla phases for this moon.
    std::optional<Schedule> ReadMoonsAndStarsMoon(const IniValues& a_ini, Body a_body) {
        const bool        masser = a_body == Body::kMasser;
        const std::string section = masser ? "masser" : "secunda";

        const auto* paths = Find(a_ini, section, { "sphasepath", "phase path" });
        if (!paths) {
            return std::nullopt;
        }

        // The plugin's own defaults when the key is missing. 2.1 defaults
        // Secunda to one day per entry; 2.0.x defaulted both to three. The
        // key name says which version wrote the file.
        int length = masser ? 3 : 1;
        if (const auto* v = Find(a_ini, section, { "iphaselengthindays" })) {
            length = std::atoi(v->front().c_str());
        } else if (const auto* old = Find(a_ini, section, { "phase length in days" })) {
            length = std::atoi(old->front().c_str());
        } else if (Find(a_ini, section, { "phase path" })) {
            length = 3;
        }

        Schedule schedule;
        schedule.entries.reserve(paths->size());
        for (std::size_t i = 0; i < paths->size(); ++i) {
            schedule.entries.push_back(PhaseOfTexture((*paths)[i], i, paths->size()));
        }

        // A zero length makes the plugin never update the phase, so the moon
        // stays on its first texture forever. Mirrored by Schedule::At.
        schedule.daysPerEntry = std::max(0, length);
        schedule.cycleDays = static_cast<int>(paths->size()) * schedule.daysPerEntry;
        return schedule;
    }

    std::string Describe(const Schedule& a_schedule) {
        std::string phases;
        for (const auto phase : a_schedule.entries) {
            phases += (phases.empty() ? "" : ",") + std::to_string(static_cast<int>(phase));
        }
        return std::format("{} entries x {}d = {}-day cycle [{}]", a_schedule.entries.size(),
                           a_schedule.daysPerEntry, a_schedule.cycleDays, phases);
    }

    bool LoadMoonsAndStars() {
        if (!Settings::useMoonsAndStars) {
            logger::info("moons: Moons and Stars detection is off in the INI");
            return false;
        }

        // Loaded, not merely present on disk. A disabled mod in MO2 leaves no
        // file in the virtual Data folder, but checking the module is what
        // says the hooks are really in the game.
        if (!GetModuleHandleW(kMoonsAndStarsDll)) {
            logger::info("moons: Moons and Stars not loaded; using vanilla phases");
            return false;
        }

        const auto ini = ReadIni(kMoonsAndStarsIni);
        if (!ini) {
            logger::warn("moons: po3_MoonMod.dll is loaded but {} could not be read; "
                         "using vanilla phases",
                         kMoonsAndStarsIni);
            return false;
        }

        auto masser = ReadMoonsAndStarsMoon(*ini, Body::kMasser);
        auto secunda = ReadMoonsAndStarsMoon(*ini, Body::kSecunda);

        // The plugin installs its phase hooks only when BOTH moons have a
        // texture list; otherwise it leaves the vanilla phases alone. Follow
        // it either way, or the calendar would disagree with the sky.
        if (!masser || !secunda) {
            logger::info("moons: Moons and Stars has no phase list for {}; it leaves the "
                         "vanilla phases in place, and so does the calendar",
                         !masser ? "Masser" : "Secunda");
            return false;
        }

        g_mas[static_cast<int>(Body::kMasser)] = std::move(*masser);
        g_mas[static_cast<int>(Body::kSecunda)] = std::move(*secunda);

        logger::info("moons: following Moons and Stars - Sky Overhaul");
        logger::info("moons:   Masser:  {}", Describe(g_mas[static_cast<int>(Body::kMasser)]));
        logger::info("moons:   Secunda: {}", Describe(g_mas[static_cast<int>(Body::kSecunda)]));
        return true;
    }

    // The day counter the cycle is measured against.
    //
    // RE::Calendar::GetDaysPassed() rather than RE::Sky, deliberately. Sky is
    // only valid in a loaded world, so reading the phase from it would fail in
    // exactly the places a menu can still be opened. The day counter is the
    // same number the engine -- and Moons and Stars -- feed their phase update.
    //
    // Returns 0 when the Calendar is not up, which pairs with GameDate::Today's
    // fallback to the vanilla start date: both then describe day zero of a
    // fresh game, so the grid is self-consistent rather than half-anchored.
    int DaysPassed() {
        auto* calendar = RE::Calendar::GetSingleton();
        if (!calendar) {
            return 0;
        }

        // Floor, not round. The counter is fractional -- it carries the time of
        // day -- and the phase must not tick over at noon. Moons and Stars
        // truncates to uint32, which is the same thing for a positive count.
        return static_cast<int>(std::floor(calendar->GetDaysPassed()));
    }

    // `date` as a value of the game's day counter.
    //
    // Anchored on today and walked by the day difference, exactly as
    // GameDate::WeekdayOf is and for the same reason: there is no epoch a date
    // could be resolved against on its own.
    std::int64_t AbsoluteDay(const Moons::Cycle& a_cycle, const GameDate::Date& a_date) {
        return static_cast<std::int64_t>(a_cycle.daysPassed) +
               GameDate::DaysBetween(a_cycle.today, a_date);
    }

    const Schedule& ScheduleFor(const Moons::Cycle& a_cycle, Body a_body) {
        const auto* schedule = a_body == Body::kMasser ? a_cycle.masser : a_cycle.secunda;
        return schedule ? *schedule : g_vanilla;
    }
}

namespace Moons {

    Phase Schedule::At(std::int64_t day) const {
        if (entries.empty()) {
            return Phase::kFull;
        }
        if (daysPerEntry <= 0 || cycleDays <= 0) {
            return entries.front();
        }

        // C++ % keeps the sign of the dividend, so a date before the save began
        // would index backwards out of the table. Bias into range.
        std::int64_t dayInCycle = day % cycleDays;
        if (dayInCycle < 0) {
            dayInCycle += cycleDays;
        }

        // Clamped for a vanilla cycle configured longer than its phases: a
        // 26-day cycle over eight 3-day phases leaves the last phase running
        // long rather than overrunning the table.
        const auto index = std::min(static_cast<std::size_t>(dayInCycle / daysPerEntry),
                                    entries.size() - 1);
        return entries[index];
    }

    void Load() {
        // The vanilla shape comes from CalendarUI.ini; validated positive at
        // load (see Settings::Load), and again here because this is the value
        // that gets divided by.
        g_vanilla.daysPerEntry = std::max(1, Settings::MoonDaysPerPhase());
        g_vanilla.cycleDays = std::max(1, Settings::MoonCycleDays());

        g_source = LoadMoonsAndStars() ? Source::kMoonsAndStars : Source::kVanilla;

        if (g_source == Source::kVanilla) {
            logger::info("moons: vanilla phases, {}", Describe(g_vanilla));
        }
    }

    Source ActiveSource() {
        return g_source;
    }

    void RefreshNames() {
        for (auto& name : g_phaseNames) {
            name.clear();
        }
        for (auto& body : g_labelledNames) {
            for (auto& name : body) {
                name.clear();
            }
        }
    }

    Cycle Cycle::Current() {
        Cycle cycle{};
        cycle.today = GameDate::Today();
        cycle.daysPassed = DaysPassed();

        if (g_source == Source::kMoonsAndStars) {
            cycle.separate = true;
            cycle.masser = std::addressof(g_mas[static_cast<int>(Body::kMasser)]);
            cycle.secunda = std::addressof(g_mas[static_cast<int>(Body::kSecunda)]);
        } else {
            cycle.masser = std::addressof(g_vanilla);
            cycle.secunda = std::addressof(g_vanilla);
        }
        return cycle;
    }

    Phase Cycle::PhaseOf(Body body, const GameDate::Date& date) const {
        return ScheduleFor(*this, body).At(AbsoluteDay(*this, date));
    }

    bool Cycle::IsMarked(Body body, const GameDate::Date& date) const {
        const auto& schedule = ScheduleFor(*this, body);
        const auto  day = AbsoluteDay(*this, date);
        return schedule.At(day) != schedule.At(day - 1);
    }

    const std::string& PhaseName(Phase phase) {
        // Returned for an out-of-range phase, which cannot happen from our own
        // enum but keeps the reference valid rather than dangling if it did.
        static const std::string kUnknown = "?";

        const int index = static_cast<int>(phase);
        if (index < 0 || index >= kPhaseCount) {
            return kUnknown;
        }

        if (g_phaseNames[index].empty()) {
            g_phaseNames[index] =
                Localization::Get(kPhaseKeys[index], kFallbackPhaseNames[index]);
        }

        // A view into the cache, which lives until RefreshNames(). The caller
        // hands this straight to GFxValue, which borrows the pointer without
        // copying -- so returning by value meant a std::string built per
        // marked cell and kept alive in the menu's string store for no reason.
        return g_phaseNames[index];
    }

    const std::string& LabelledPhaseName(Body body, Phase phase) {
        static const std::string kUnknown = "?";

        const int b = static_cast<int>(body);
        const int p = static_cast<int>(phase);
        if (b < 0 || b >= kBodyCount || p < 0 || p >= kPhaseCount) {
            return kUnknown;
        }

        auto& cached = g_labelledNames[b][p];
        if (cached.empty()) {
            cached = Localization::Get(kBodyKeys[b], kFallbackBodyNames[b]) + ": " + PhaseName(phase);
        }
        return cached;
    }

}
