#!/usr/bin/env python3
"""Unit tests for scripts/sync_credits.py full multi-category tier ladder & stargazer flair."""

import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
import sync_credits  # noqa: E402


def main() -> int:
    issues = [
        # EliteHunter: 15 verified issues -> Tier 4 Elite Bug Hunter
        *[
            {"user": {"login": "EliteHunter"}, "labels": [{"name": "confirmed"}], "body": "repro", "created_at": "2026-12-02T00:00:00Z"}
            for _ in range(15)
        ],
        # AliceQA: 5 verified issues -> Tier 3 Bug Hunter
        *[
            {"user": {"login": "AliceQA"}, "labels": [{"name": "confirmed"}], "state_reason": "completed", "body": "", "created_at": f"2026-12-0{i}T00:00:00Z"}
            for i in range(1, 6)
        ],
        # VideoGuy: 1 verified issue with .mp4 clip -> Tier 2 Clip Chronicler
        {"user": {"login": "VideoGuy"}, "labels": [{"name": "bug"}], "body": "Clip: https://example.com/sh3_battle.mp4", "created_at": "2026-12-02T00:00:00Z"},
        # ShotGal: 1 verified issue with screenshot -> Tier 2 Visual Scout
        {"user": {"login": "ShotGal"}, "labels": [{"name": "playtest"}], "body": "![hud](https://github.com/user-attachments/assets/abc.png)", "created_at": "2026-12-02T00:00:00Z"},
        # BobTester: 1 closed+completed issue with no labels -> Tier 1 Playtester (maintainer closed as completed!)
        {"user": {"login": "BobTester"}, "state": "closed", "state_reason": "completed", "labels": [], "body": "Ran great!", "created_at": "2026-12-01T00:00:00Z"},
        # Spammer: open unlabeled / spam / not_planned -> MUST BE IGNORED
        {"user": {"login": "SpamTroll"}, "state": "open", "labels": [], "body": "junk.png", "created_at": "2026-12-01T00:00:00Z"},
        {"user": {"login": "SpamTroll"}, "labels": [{"name": "bug"}, {"name": "spam"}], "body": "junk.mp4", "created_at": "2026-12-01T00:00:00Z"},
        {"user": {"login": "SpamTroll"}, "labels": [{"name": "bug"}], "state_reason": "not_planned", "body": "", "created_at": "2026-12-01T00:00:00Z"},
        # Creator NfgOdin -> excluded (pinned in C++)
        {"user": {"login": "NfgOdin"}, "labels": [{"name": "bug"}], "body": "", "created_at": "2026-12-01T00:00:00Z"},
        # IdeaPerson: 1 shipped enhancement -> Idea Architect (tier 1)
        {"user": {"login": "IdeaPerson"}, "state": "closed", "state_reason": "completed", "labels": [{"name": "enhancement"}], "body": "Add .DDS!", "created_at": "2026-12-02T00:00:00Z"},
        # VisionaryUser: 3 shipped feature requests -> Feature Visionary (tier 2)
        *[{"user": {"login": "VisionaryUser"}, "state": "closed", "state_reason": "completed", "labels": [{"name": "feature"}], "body": "Idea", "created_at": "2026-12-02T00:00:00Z"} for _ in range(3)],
        # Unaccepted open feature request -> ignored until accepted & shipped!
        {"user": {"login": "WishlistOnly"}, "state": "open", "labels": [{"name": "enhancement"}], "body": "Remake in UE5", "created_at": "2026-12-02T00:00:00Z"},
    ]
    merged_prs = [
        # LangHero: 5 merged lang PRs -> Tier 3 Grand Archivist
        *[{"number": 100 + i, "merged_at": "2026-12-02T00:00:00Z", "user": {"login": "LangHero"}} for i in range(5)],
        # ModWizard: 3 merged mod PRs -> Tier 2 Mod Craftsman
        *[{"number": 200 + i, "merged_at": "2026-12-02T00:00:00Z", "user": {"login": "ModWizard"}} for i in range(3)],
        # ArtMage: 1 merged cover PR -> Tier 1 Artist
        {"number": 300, "merged_at": "2026-12-02T00:00:00Z", "user": {"login": "ArtMage"}},
        # CodeDev: 10 merged code PRs -> Tier 3 Engine Architect
        *[{"number": 400 + i, "merged_at": "2026-12-02T00:00:00Z", "user": {"login": "CodeDev"}} for i in range(10)],
        # Unmerged PR -> ignored
        {"number": 999, "merged_at": None, "user": {"login": "UnmergedUser"}},
    ]
    pr_files = {
        **{100 + i: ["assets/lang/ru.json"] for i in range(5)},
        **{200 + i: ["assets/mods/koudelka/MyMod/mod.json"] for i in range(3)},
        300: ["assets/covers/custom.png"],
        **{400 + i: ["host/window.cpp"] for i in range(10)},
        999: ["host/window.cpp"],
    }

    auto = sync_credits.compute_auto_entries(
        issues, merged_prs, pr_files, "2026-12-02", stargazers={"aliceqa", "modwizard"}
    )
    testers = {e["name"]: e for e in auto["testers"]}
    assert testers["EliteHunter"]["role"] == "Elite Bug Hunter" and testers["EliteHunter"]["tier"] == 4
    assert testers["AliceQA"]["role"] == "Bug Hunter" and testers["AliceQA"]["tier"] == 3 and testers["AliceQA"]["stargazer"] is True
    assert testers["VideoGuy"]["role"] == "Clip Chronicler" and testers["VideoGuy"]["tier"] == 2
    assert testers["ShotGal"]["role"] == "Visual Scout" and testers["ShotGal"]["tier"] == 2
    assert testers["BobTester"]["role"] == "Playtester" and testers["BobTester"]["tier"] == 1 and testers["BobTester"]["stargazer"] is False
    assert "SpamTroll" not in testers and "NfgOdin" not in testers

    trans = {e["name"]: e for e in auto["translators"]}
    assert trans["LangHero"]["role"] == "Grand Archivist" and trans["LangHero"]["tier"] == 3
    assert trans["ArtMage"]["role"] == "Artist" and trans["ArtMage"]["tier"] == 1

    mods = {e["name"]: e for e in auto["modders"]}
    assert mods["ModWizard"]["role"] == "Mod Craftsman" and mods["ModWizard"]["tier"] == 2 and mods["ModWizard"]["stargazer"] is True

    thx = {e["name"]: e for e in auto["special_thanks"]}
    assert thx["CodeDev"]["role"] == "Engine Architect" and thx["CodeDev"]["tier"] == 3

    comm = {e["name"]: e for e in auto["community_helpers"]}
    assert comm["IdeaPerson"]["role"] == "Idea Architect" and comm["IdeaPerson"]["tier"] == 1
    assert comm["VisionaryUser"]["role"] == "Feature Visionary" and comm["VisionaryUser"]["tier"] == 2
    assert "WishlistOnly" not in comm and "IdeaPerson" not in testers

    # Verify manual entries + collective GitHub Stargazers star count update
    existing = {
        "version": 1,
        "updated": "2026-12-01",
        "supporters": [{"name": "KindPatron", "role": "Supporter", "note": "Thank you!", "manual": True}],
        "testers": [{"name": "AliceQA", "role": "Lead Tester", "note": "Custom manual credit", "manual": True}],
        "modders": [],
        "translators": [],
        "community_helpers": [{"name": "u/RedditGuide", "role": "Nemeton Elder", "tier": 3, "manual": True}],
        "special_thanks": [{"name": "GitHub Stargazers", "role": "Community Stars", "manual": True}],
    }
    merged = sync_credits.merge_credits_roster(existing, auto, "2026-12-02", total_stars=420)
    assert len(merged["supporters"]) == 1 and merged["supporters"][0]["name"] == "KindPatron"
    assert len(merged["community_helpers"]) == 3 and merged["community_helpers"][0]["role"] == "Nemeton Elder"
    assert any(e["name"] == "IdeaPerson" and e["role"] == "Idea Architect" for e in merged["community_helpers"])
    assert any(e["name"] == "VisionaryUser" and e["role"] == "Feature Visionary" for e in merged["community_helpers"])
    sg_card = [e for e in merged["special_thanks"] if e["name"] == "GitHub Stargazers"][0]
    assert sg_card["count"] == 420
    alice_entries = [e for e in merged["testers"] if e["name"] == "AliceQA"]
    assert len(alice_entries) == 1 and alice_entries[0]["role"] == "Lead Tester"

    print("sync_credits_test: ALL PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
