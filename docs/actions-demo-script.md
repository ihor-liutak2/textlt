# TextLT Actions demo — Keep release commands ready to run

**Use case** — A developer has a change ready for release. They open a command saved with the project, copy it in one click, and run the build and tests in their shell. The same card holds a second command for rerunning failed tests.

**Format** — 60 seconds, silent, with English captions. Make the switch from TextLT to the shell visible, and show the pasted command at the prompt before running it.

## Recording setup

- Use a small CMake project named `Release Demo`, with a configured `build` directory and three tests. Open `main.cpp` in TextLT and keep a separate shell in the project directory.
- Prepare a `Release` page in the project’s Actions group. Add a card named `Pre-release checks` and use the captions below for its two blocks.

| Block caption | Command |
| --- | --- |
| `Build & test` | `cmake --build build && ctest --test-dir build --output-on-failure` |
| `Rerun failed` | `ctest --test-dir build --rerun-failed --output-on-failure` |

## Shot list

| Time | On screen | Caption |
| --- | --- | --- |
| 00:00–00:07 | Start in `main.cpp` on the version string for the release. Show the project name and the `Actions` workspace button. | Ready to ship? Run your release checks. |
| 00:07–00:15 | Open `Actions`, select `Release`, and show the `Pre-release checks` card. Let the viewer read both block captions. | Keep the commands with your project |
| 00:15–00:23 | Open `Edit Action` from the card’s context menu. Show the saved build and test command, then switch to `Tab 2` to show the separate rerun command. Close the dialog. | Save each command under its own label |
| 00:23–00:31 | Click `Build & test` and show the copy confirmation. Keep the card and the command visible until switching to the shell. | Copy the whole command in one click |
| 00:31–00:39 | Switch to the project shell. Paste the copied command at the prompt, pause briefly so viewers can read it, then press Enter. | Paste into your shell and run it |
| 00:39–00:48 | Show the real build and test output. Hold on `100% tests passed, 0 tests failed out of 3`. | Build complete. All three tests passed. |
| 00:48–00:55 | Return to the card and click `Rerun failed`. Show the copy confirmation and the separate command containing `--rerun-failed`. | Keep the retry command ready, too |
| 00:55–01:00 | Leave the card and its two labels in view. End with the invitation to save a command from the viewer’s own workflow. | Save your first release command in TextLT |

Watch the [finished demo](media/videos/actions-demo.mp4) or open the [demo page](actions-demo.html). This example follows the [software development use case](use-cases.html#software-development) and the [Actions feature description](features.html#actions).
