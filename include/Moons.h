#pragma once

// The lunar cycle: which phase Masser and Secunda show on a given date.
//
// Vanilla Skyrim does not simulate its moons. They are flat billboards with
// eight pre-rendered textures each (RE::Moon holds `stateTextures[kTotal]`),
// and the phase is chosen by a modulo on the day counter -- 24 days, eight
// phases, three days apiece. Both moons share one phase; there is no offset
// coded between them, which is why they always match in the sky.
//
// Moons and Stars - Sky Overhaul SKSE (po3_MoonMod.dll) replaces that modulo.
// Each moon then runs its own list of textures from po3_MoonMod.ini, each held
// for iPhaseLengthInDays days, and the two drift apart: by default Masser keeps
// the vanilla 24-day cycle and Secunda runs 20 days. When that plugin is
// loaded this module reads the same INI and applies the same formula, so the
// calendar agrees with the sky. See Load().
//
// Either way the phase is a pure function of the day counter, so it is
// deterministic in BOTH directions: any past or future date can be computed
// without the game ever having been there. That is what makes it usable on a
// calendar grid rather than only as a "tonight's moon" readout.
//
// Like GameDate, this layer is plain arithmetic over a Date and touches RE::
// only to anchor on the game's own day counter.

#include "GameDate.h"

namespace Moons {

    // The eight phases, in the order the engine's own enum runs
    // (RE::Moon::Phase). Phase 0 is full, and the cycle wanes from there.
    //
    // Kept in the engine's order so a value here maps straight onto the
    // vanilla texture slots -- and onto Moons and Stars' default texture
    // list, which runs in the same order.
    enum class Phase {
        kFull = 0,
        kWaningGibbous,
        kWaningQuarter,
        kWaningCrescent,
        kNew,
        kWaxingCrescent,
        kWaxingQuarter,
        kWaxingGibbous,

        kTotal
    };

    inline constexpr int kPhaseCount = static_cast<int>(Phase::kTotal);

    enum class Body {
        kMasser = 0,
        kSecunda,

        kTotal
    };

    inline constexpr int kBodyCount = static_cast<int>(Body::kTotal);

    // Where the phases come from.
    enum class Source {
        kVanilla,        // the engine's shared modulo, shaped by CalendarUI.ini
        kMoonsAndStars,  // po3_MoonMod.dll, read from po3_MoonMod.ini
    };

    // One moon's timetable: a list of phases, each held for daysPerEntry days,
    // repeating every cycleDays.
    //
    // This is the shape both sources share. Vanilla is eight entries of three
    // days over 24; Moons and Stars is one entry per texture path in its INI,
    // which may repeat a phase (Secunda's default list holds "full" for three
    // entries and "three_wan" for two), so an entry is NOT the same thing as
    // a phase change. IsMarked compares phases, not entries, for that reason.
    struct Schedule {
        std::vector<Phase> entries;
        int                daysPerEntry = 3;
        int                cycleDays = 24;

        // The phase on absolute day `day` -- the game's own day counter, which
        // may be negative for a date before the save began.
        [[nodiscard]] Phase At(std::int64_t day) const;
    };

    // Decides the source and builds the schedules. Call at kDataLoaded.
    //
    // By then every SKSE plugin is loaded (so po3_MoonMod.dll is either in the
    // process or not) and has had its kPostLoad -- which matters, because
    // Moons and Stars 2.1 rewrites its INI there, upgrading old keys to new
    // ones. Reading after that sees the file exactly as the plugin used it.
    void Load();

    [[nodiscard]] Source ActiveSource();

    // The cycle as it stands right now: the anchor, and the schedules.
    //
    // Taken ONCE per month view and then asked about each day, rather than
    // every query re-reading the game.
    //
    // The anchor is a Calendar singleton lookup plus three virtual getters
    // (GameDate::Today) and a fourth for the day counter. Asking per cell
    // repeated that around 124 times for a month to recompute a value that
    // cannot change while a single month is being pushed.
    //
    // Holding it in a value also makes the whole month consistent by
    // construction: every cell is measured against the same "today", so a
    // date rollover mid-push cannot leave one row anchored differently from
    // the next.
    struct Cycle {
        GameDate::Date today{};
        int            daysPassed = 0;

        // True when the two moons keep separate schedules, so the grid has
        // to show both. False under vanilla, where they always match and one
        // icon says everything.
        bool separate = false;

        // Point at Load()'s storage, which is built once at kDataLoaded and
        // then never changes.
        const Schedule* masser = nullptr;
        const Schedule* secunda = nullptr;

        // Reads the game and the settings. The only function here that does.
        [[nodiscard]] static Cycle Current();

        // The phase `body` shows on `date`.
        [[nodiscard]] Phase PhaseOf(Body body, const GameDate::Date& date) const;

        // Whether the grid should mark `date` for `body`.
        //
        // True on the day the phase CHANGES -- it differs from the day before.
        // Only that day is news: a phase lasts several days, so testing the
        // phase alone would mark every single cell.
        //
        // Tested by comparison rather than by "first day of an entry" because
        // a Moons and Stars schedule may list the same phase twice in a row;
        // the second entry starts a new texture slot but shows the same moon.
        [[nodiscard]] bool IsMarked(Body body, const GameDate::Date& date) const;
    };

    // Untranslated names, used as the fallback behind $CalendarUI_Moon* keys.
    inline constexpr const char* kFallbackPhaseNames[kPhaseCount] = {
        "Full Moon",      "Waning Gibbous",  "Third Quarter", "Waning Crescent",
        "New Moon",       "Waxing Crescent", "First Quarter", "Waxing Gibbous"
    };

    // The translation key for each phase, so a localized game can name them.
    inline constexpr const char* kPhaseKeys[kPhaseCount] = {
        "CalendarUI_MoonFull",           "CalendarUI_MoonWaningGibbous",
        "CalendarUI_MoonThirdQuarter",   "CalendarUI_MoonWaningCrescent",
        "CalendarUI_MoonNew",            "CalendarUI_MoonWaxingCrescent",
        "CalendarUI_MoonFirstQuarter",   "CalendarUI_MoonWaxingGibbous"
    };

    inline constexpr const char* kFallbackBodyNames[kBodyCount] = { "Masser", "Secunda" };
    inline constexpr const char* kBodyKeys[kBodyCount] = { "CalendarUI_Masser",
                                                           "CalendarUI_Secunda" };

    // The phase's display name, translated when a key is present.
    //
    // Returns a reference to an internal cache entry that lives until
    // RefreshNames(), so .c_str() can be handed straight to a GFxValue --
    // which borrows the pointer rather than copying it -- without a string
    // being built per marked cell.
    [[nodiscard]] const std::string& PhaseName(Phase phase);

    // "Masser: Full Moon" -- the phase name with the moon it belongs to, for
    // when the two moons differ and a bare phase name would not say which.
    // Same lifetime rules as PhaseName.
    [[nodiscard]] const std::string& LabelledPhaseName(Body body, Phase phase);

    // Drops cached names so the next call re-reads the translation. Paired
    // with GameDate::RefreshNames.
    void RefreshNames();

}
