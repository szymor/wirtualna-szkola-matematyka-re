Wirtualna Szkoła – Matematyka: a C/SDL3 port of the player
==========================================================

This package holds only the player. You need your own copy of the CD
"Wirtualna Szkoła – Matematyka" (YDP, 1998) as an ISO image or as a folder
with the disc's contents. No game data is included; the content belongs to
its owners.

Running
  wsm YDP_WS_MAT.iso          (Linux: ./wsm YDP_WS_MAT.iso)
  wsm path/to/disc-folder
or put the .iso file next to the program and start it without arguments
(on Windows: double-click wsm.exe, or drop the .iso onto it).

  Alt+Enter or F11   window / full screen
  --fullscreen       start in full screen

Saved progress and printed diplomas (PNG files) are kept in the user data
folder: ~/.local/share/YDP/WSMatem/ on Linux, %APPDATA%\YDP\WSMatem\ on
Windows. Text typed into the edit boxes is drawn with the Windows fonts
Arial and Times New Roman when they are found, else with the bundled
Liberation fonts (fonts/).

Uruchamianie (po polsku)
  Potrzebna jest własna płyta „Wirtualna Szkoła – Matematyka” w postaci
  obrazu .iso albo katalogu z jej zawartością. Pakiet nie zawiera danych
  gry. Uruchom „wsm obraz.iso” albo umieść plik .iso obok programu i uruchom
  go bez argumentów. Alt+Enter lub F11 przełącza pełny ekran.

Licences
  The player is free software under the GNU General Public License,
  version 3 or later (COPYING). The bundled components and their licences
  are listed in licenses/NOTICE.txt.
