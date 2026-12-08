// Games: Bimaru (games_bimaru.ino). Ids S_BIM_*; see strings.h for the format.
// The board sizes' names are Mines' (S_MINES_SMALL...), and so is "best %s" (S_MINES_BEST).
S(S_BIM_SIZE_LINE, "%d x %d, %d ships")  // columns, rows, ships: under a size's button on the New game card (9pt, ~350 px)
S(S_BIM_WON, "Fleet found in %s!")  // solved; %s the time, "2:47". Bold 12pt, two lines of ~300 px
S(S_BIM_WON_BEST, "Fleet found in %s, a best!")  // ... the quickest at this size yet
S(S_BIM_L_UNDER_WAY, "A puzzle under way")  // the launcher, under the name (9pt, ~110 px, two lines)
S(S_BIM_L_WON, "Solved %d")  // the launcher: puzzles solved, all sizes
S(S_BIM_L_HINT, "Find the fleet")  // the launcher, before any solve
S(S_BIM_HINT, "Hint")  // a button: ~150 px upright, ~300 sideways (bold 12pt)
S(S_BIM_HOW, "Tap a square once for water, twice for a ship, again to clear it. Tap a ringed number to fill its line with water.")  // 9pt: three lines upright (~450 px), five sideways (~300 px)
S(S_BIM_H_WRONG, "The ringed square is marked wrong.")  // the hints: bold 9pt, three lines upright (~450 px), five sideways (~300 px); the square is ringed on the board
S(S_BIM_H_GIVEN_SHIP, "The ringed square is a ship: the given piece beside it goes on this way.")
S(S_BIM_H_GIVEN_WATER, "The ringed square is water: the given piece beside it doesn't go on this way.")
S(S_BIM_H_CORNER, "The ringed square is water: it touches a ship at a corner.")
S(S_BIM_H_ROW_DONE, "The ringed square is water: its row has all its ships.")
S(S_BIM_H_COL_DONE, "The ringed square is water: its column has all its ships.")
S(S_BIM_H_ROW_FILL, "The ringed square is a ship: its row needs every square still open.")
S(S_BIM_H_COL_FILL, "The ringed square is a ship: its column needs every square still open.")
S(S_BIM_H_FLEET, "The ringed square is water: the ship beside it is as long as the longest still to find, so it ends here.")  // a ship closed off: as long as the longest ship not yet found
S(S_BIM_H_TRY, "The ringed square is a ship. Can you see why?")  // no simple step left: the square is a ship, the player works out why
S(S_BIM_CHECK, "Check")  // a button beside Hint: ~140 px upright, ~150 sideways (bold 12pt)
S(S_BIM_CHECK_OK, "No mistakes so far.")  // after Check, bold 9pt like the hints
S(S_BIM_CHECK_WRONG, "Wrong marks crossed out: %d")  // after Check: how many marks are wrong (they're crossed out on the board)
S(S_BIM_WON_HELP, "Fleet found in %s, with help!")  // solved with Hint or Check (no best time); %s the time. Bold 12pt, two lines of ~300 px
