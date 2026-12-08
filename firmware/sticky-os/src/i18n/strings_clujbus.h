// The ClujBus app (clujbus.ino): Cluj-Napoca's public transport timetables. Ids S_BC_* and S_APP_CLUJBUS; see
// strings.h for the format. "ClujBus" is the app's name: it stays as it is in every language. Line labels,
// terminus names and the lines' route names come from the timetables and are never translated.
S(S_APP_CLUJBUS, "ClujBus")  // the app's name: under its icon (12pt, ~180 px), the status bar, the title
S(S_BC_STATUS, "%s · Schedule · next 20 minutes")  // the time in Cluj, then what the table shows; 12pt, ~280 px (portrait: 480 - refresh icon)
S(S_BC_ALL, "All")  // the segmented control over a table: both ends' departures; bold 12pt, ~90 px
S(S_BC_TUR, "Outbound")  // departures from each line's first end (Tur)
S(S_BC_RETUR, "Return")  // departures from each line's other end (Retur)
S(S_BC_LINES, "Lines")  // a big button and a title, bold 18pt, ~170 px
S(S_BC_AREAS, "Neighborhoods")  // the same: the list of neighborhoods, bold 18pt, ~200 px
S(S_BC_STAR_HINT, "Star a neighborhood to see it here.")  // on the home screen with no favorite, 12pt, two lines at most
S(S_BC_NONE, "No departures in 20 min")  // where the table goes when it is empty, bold 18pt (12pt in a line's own table)
S(S_BC_NEXT_TODAY, "Next: %s · line %s")  // under it: the time and the line's number
S(S_BC_NEXT_TOMORROW, "Next: %s (tomorrow) · line %s")
S(S_BC_NEXT_DAY, "Next: %s (%s) · line %s")  // the time, the day's short name ("Mon"), the line
S(S_BC_WAIT_TIME, "Waiting for the time")  // the clock isn't set yet, bold 18pt
S(S_BC_NEXT_PAGE, "Next")  // a page button, 12pt, ~90 px (Back is S_BACK)
S(S_BC_MODE_BUS, "Bus")  // a line's kind, in the list of lines, 9pt, ~80 px
S(S_BC_MODE_MINIBUS, "Minibus")
S(S_BC_MODE_TRAM, "Tram")
S(S_BC_MODE_TROLLEYBUS, "Trolleybus")
S(S_BC_SEARCH_LINE, "Search line")  // the Lines list's search field, 12pt, ~160 px; also the keyboard's hint
S(S_BC_SEARCH_AREA, "Search neighborhood")  // the Neighborhoods list's search field, 12pt, ~230 px
S(S_BC_NO_RESULTS, "No results")  // a list the search left empty, bold 18pt
