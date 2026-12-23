# Release checklist

Use this list for every OSDS release (every release pushed to `main` and tagged). The rule: **a release is a package that people can download and play.** A release is not done until every box is ticked or the release notes name the open item.

Copy this list into the release's report (`docs/release/v<version>-report.md`) and tick it there.

## 1. Gate

- [ ] The driving checklist for the release is complete (for 2.0.0: `docs/release/driving-checklist.md`): every row PASS, or KNOWN with the reason in the release notes.
- [ ] `scripts\check.ps1` passes on the release commit (all `OSDS.*` tests).
- [ ] `scripts\drive-robot.ps1` passes (no judged spin for any car).
- [ ] `docs/release/bugs.md` lists every bug found, with its owner and status.

## 2. Version and notes

- [ ] `ProjectVersion` in `Config/DefaultGame.ini` is the new version.
- [ ] No "LEAD FILLS IN" is left: `git grep -n "LEAD FILLS IN" -- docs/release/notes`.
- [ ] `CHANGELOG.md`: the version's section is short (a bold one-line theme, at most 8 bullets, known issues); the full text goes in `docs/release/notes/<version>.md`, linked from the section.

## 3. Package

- [ ] Before the build: `Source/OSDS/Private/Gameplay/OsdsUpdateKey.h` has the public key. Is it empty? Then the game cannot update itself, now or later, and only opens the release page. Make the key once, on the release PC, with `scripts\sign-update.ps1 -NewKey`, and commit the file.
- [ ] `powershell -ExecutionPolicy Bypass -File scripts\release.ps1` ends with `RELEASE PACKAGE OK`. It:
  - builds `tools\atlas.exe` from `helper\atlas.mjs` (Bun),
  - packages Shipping with `scripts\package.ps1 -Configuration Shipping -Zip`,
  - builds the installer with Inno Setup 6 (`packaging\windows\osds.iss`, `scripts\installer.ps1`),
  - writes `OSDS-<version>-SHA256SUMS.txt`,
  - runs the packaged game's self-test (`-OsdsShellSelfTest`).
- [ ] The zip has no `.pdb` files and no `Saved` folder.
- [ ] The package has `Engine\Extras\Redist\en-us\vc_redist.x64.exe` and `GameInputRedist.msi`, both signed by Microsoft (`scripts\installer.ps1` stops without them), and `python scripts\dep-check.py <package>` finds no DLL that is neither shipped, part of Windows, nor installed by those two.
- [ ] After the installer is built and tested: `scripts\sign-update.ps1 -Setup <setup.exe>[,<light setup.exe>] -Notes <notes>` on the same PC puts the signature lines at the end of the release notes. They are HTML comments that nobody sees on the page. Keep them when you edit the release: without them no player can update from the game. A setup that is built again needs a new signature.

## 4. Installer test (on the release PC, as a normal user)

The release PC already has the Microsoft runtimes, so this test cannot prove a clean PC. Do the clean test too: [clean-pc-test.md](clean-pc-test.md), on a PC or Windows Sandbox that never had them, and write its result in the release report.

- [ ] Run the setup; choose "Install for me only". It installs without administrator rights. The log (`/LOG=<file>`) says "Visual C++ runtime: already installed" and "GameInput: already installed".
- [ ] Start OSDS from the Start menu. The car drives (pad and keyboard), the camera changes, the sound plays.
- [ ] Quit, start again: the settings are kept.
- [ ] Uninstall from Settings > Apps. The program folder and the Start menu entry are gone.
- [ ] Write the result in `docs/release/evidence/installer.txt`.

## 5. Screenshots and docs

- [ ] 6 to 10 in-game screenshots from the Shipping build of this release in `docs/images/release-<version>/` (the cars, the cockpit, day and night, a town and a rural road).
- [ ] `README.md`: the screenshots, what is new, the download link.
- [ ] `docs/install.md`: system requirements and install steps are current.
- [ ] `docs/controls.md`: every binding is current (the `OSDS.Gameplay.Input.BindingsMatchControlsDoc` test checks the table).

## 6. Publish

- [ ] Merge the release branch to `main` and push.
- [ ] Tag: `git tag v<version>` and `git push origin v<version>`.
- [ ] `gh release create v<version> --title "OSDS <version>" --notes-file <notes>` with the setup, the zip, the checksums and the screenshots attached. Use `--prerelease` when any gate row is not PASS.
- [ ] The release is marked Latest and is not a prerelease (GitHub's `releases/latest` skips prereleases). Open https://simcruisegame.github.io/osds/download/ : it must start this version's setup, also with JavaScript off (then it opens the release page). It finds the file by the end of its name, `-windows-x64-setup.exe`: do not change that ending.
- [ ] Download the setup from the release page and check its SHA-256 against the checksums file.
- [ ] Write `docs/release/v<version>-report.md`: the gate results with numbers, the bugs fixed, the bugs routed, the release URL, the file sizes and the open items for the next release.

## 7. Findability (people must find the game on Google and GitHub)

- [ ] Release notes start with one plain sentence that says what the game is, with the search words: "OSDS <version> is a free, open-source driving simulator for Windows: drive the real roads anywhere in the US, made in Unreal Engine 5."
- [ ] Website `docs/index.html` (GitHub Pages, https://simcruisegame.github.io/osds/): change the version in the hero line and in `softwareVersion` (JSON-LD), change the screenshots if new ones are better, and set `<lastmod>` in `docs/sitemap.xml` to the release date. Keep the facts true: do not claim a feature that the release does not have.
- [ ] `README.md` and `docs/index.html` say the same things (platforms, cars, famous roads, questions). The famous roads come from `Source/OSDS/Private/Gameplay/OsdsFamousRoads.cpp`.
- [ ] Every screenshot has alt text that says the place, the car and the view.
- [ ] Repository description and topics are current: `gh repo view simcruisegame/osds --json description,homepageUrl,repositoryTopics`. The homepage is the website. Remove a topic that is no longer true.
- [ ] `docs/images/social-preview.png` (1280 x 640) still shows the game as it is; if you change it, ask the project owner to upload it again in Settings > General > Social preview.
- [ ] `CREDITS.md`: each new model, data source, car, texture, font or library has its maker, licence and link.
- [ ] After the push, open the website and check that the page, the images and the download link work. Check GitHub search: `gh search repos "driving simulator" --limit 50 --json fullName` and write the rank in the release report.

## 8. Clean up (hygiene)

- [ ] Each lane runs `powershell -ExecutionPolicy Bypass -File scripts\clean-lane.ps1` on its own checkout, reads the list, then runs it again with `-Apply` (add `-Package` when its package outputs are old). See "Hygiene" in `docs/team/dev-loop.md`.
- [ ] Idle lanes: `-Package -Build -Apply`, or remove the worktree after its commits are on origin.
- [ ] Write the free space on D: in the release report.
