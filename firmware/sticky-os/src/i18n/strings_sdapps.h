// Installed apps (sdapps.ino): signed packages kept on the board, or its microSD card when the board is full.
S(S_APP_SDAPPS, "SD apps")  // the slot installed apps run in (no icon of its own): seen only in the log
// Installed apps in Settings > Home screen apps (sticky-os.ino), and an app that won't open (sdapps.ino).
S(S_SDAPPS_INSTALLED, "Installed apps")                  // a header in the list
S(S_SDAPPS_STORAGE, "%d KB of %d KB on the board")       // what installed apps take of their room on the board
S(S_SDAPPS_CARD_IN, "microSD card in")
S(S_SDAPPS_NO_CARD, "No microSD card")
S(S_SDAPPS_ON_BOARD, "on the board")
S(S_SDAPPS_ON_CARD, "on the microSD card")
S(S_SDAPPS_NONE, "None yet")
S(S_SDAPPS_NONE_HINT, "Add them on %s: Apps, Get more apps")  // %s: the setup page's address
S(S_SDAPPS_UNBLOCK, "Let stopped apps open again")
S(S_SDAPPS_UNBLOCK_HINT, "Each one crashed the board once")
S(S_SDAPPS_CARD_OUT, "It's on the microSD card. Put the card back in to open it.")
S(S_SDAPPS_BLOCKED_HINT, "Settings > Home screen apps can let it open again.")
S(S_SDAPPS_REINSTALL_HINT, "Install it again on %s. If it still won't open, update Sticky OS: Settings > Software update.")  // %s: the setup page's address; under a signature that doesn't match
// An installed app's state, on the board's screens (the log and the setup app keep the English).
S(S_SDAPPS_ST_OK, "Signed by the Sticky OS store")
S(S_SDAPPS_ST_CARD_OUT, "On the microSD card: put it back in to open it")
S(S_SDAPPS_ST_UNSIGNED, "Not signed: it won't open")
S(S_SDAPPS_ST_BAD_SIG, "Signature doesn't match: it won't open")
S(S_SDAPPS_ST_CHANGED, "Changed since it was signed: it won't open")
S(S_SDAPPS_ST_NEWER_API, "Needs a newer Sticky OS")
S(S_SDAPPS_ST_BAD, "Not a valid package")
S(S_SDAPPS_ST_BLOCKED, "Stopped: it crashed the board")
S(S_SDAPPS_CRASHED, "%s crashed the board and was stopped")  // %s: the app's id
