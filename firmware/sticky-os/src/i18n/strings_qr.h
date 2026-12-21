// The QR codes app (qrapp.ino): Guest WiFi QR and custom website/link/text QR cards.
S(S_APP_QR, "QR codes")  // the app's name: under its icon (12pt, ~180 px), the status bar
S(S_QR_SETUP_TITLE, "QR codes")  // the setup card's title, bold 18pt
S(S_QR_SETUP, "Show a Guest WiFi QR code, or up to six website, link or text cards for guests to scan.")
S(S_QR_GUEST_WIFI, "Guest WiFi")  // title of the Guest WiFi card, bold 18pt / 24pt
S(S_QR_CARD_DEFAULT, "QR code")  // fallback title for a card without a label
S(S_QR_TAILSCALE, "Scan to add this board to Tailscale")  // the login card while Tailscale waits (tailscale.h)
S(S_QR_OPEN, "Open network")  // shown under SSID when Guest WiFi has no password (9pt)
S(S_QR_SCAN_WIFI, "Scan to join")  // eyebrow next to WiFi icon on the Guest WiFi card (bold 9pt)
S(S_QR_PREV, "Prev")  // previous card button (bold 9pt, ~90 px)
S(S_QR_NEXT, "Next")  // next card button (bold 9pt, ~90 px)
S(S_QR_FULL_HINT, "Double-tap for full screen")  // at the foot until full screen has been used once (9pt)
S(S_QR_ERR, "Couldn't make this QR code")  // shown if a payload can't be encoded (bold 12pt)
