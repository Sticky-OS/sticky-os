"""The card test: a dashboard with every common card type (captured from Home Assistant, cards_config.json)
rendered by ha.c, and what each card must turn into. ./cards.py (after run_ha.sh built ha.o)."""
import os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
cli = os.path.join(HERE, "build/render_cli")
subprocess.run(["c++", "-std=c++17", "-g", "-fsanitize=address,undefined", "-o", cli, os.path.join(HERE, "render_cli.cpp"), os.path.join(HERE, "build/ha.o")], check=True)
out = subprocess.run([cli, os.path.join(HERE, "fixtures/cards_config.json"), os.path.join(HERE, "fixtures/cards_states.json"), "0"], capture_output=True, text=True, check=True).stdout
views = {v.split("\n")[0].split("|")[1]: v.split("\n")[1:] for v in out.split("====\n")[:-1]}
fails = 0
def check(ok, what):
    global fails
    if not ok: fails += 1; print("FAIL", what)
clasic = views["Clasic"]
names = [l.split("|")[1] for l in clasic if l.startswith("E|")]
# An attribute isn't shown as the entity's state: the card and the row are counted as not shown.
check("Entity cu atribut" not in names and "Soare, elevație" not in names, "attribute shown as a state")
# The buttons row of the entities card: its entities.
rows = clasic[:clasic.index("H|Glance")]
check(sum(l.startswith("E|light.sticky_test_living") or l.startswith("E|Living room") for l in rows) == 1 and any("Heating" in l or "switch.sticky_test_heating" in l for l in rows), "buttons row")
# entity-filter: "off" cameras (none are), "on" cameras (two), humidity > 50, a regex it can't judge.
check(names.count("Camera 3 Online") == 0, "entity-filter kept a camera that is on, for off")
check("H|Camere pornite" in clasic and names.count("Camera 2 Online") == 2, "entity-filter on")
check(any("umiditate" in n.lower() or "Umiditate" in n for n in names[-6:]), "entity-filter > 50")
check("H|Regex" not in clasic, "regex filter shown")
check("H|Camere căzute" not in clasic, "an empty entity-filter's title")
check(any(l.startswith("E|Bedroom blind|Open 40%|") for l in clasic), "blind position: " + str([l for l in clasic if "blind" in l]))
# A conditional row whose condition holds, a custom row counted.
check(names.count("Visitors today") == 1, "conditional row")
# Markdown: the table as cells, no |---| line.
check("M|a \u00b7 b" in clasic and "M|1 \u00b7 2" in clasic and not any("---" in l for l in clasic), "markdown table")
# history, statistics graph, statistic, template markdown, picture-glance, area, map, iframe, logbook, mushroom,
# the attribute card and row, the entities footer graph, the regex filter, the custom row
check("N|15" in clasic, "cards not shown: " + str([l for l in clasic if l.startswith("N|")]))
if fails: print(f"{fails} failed"); sys.exit(1)
print("cards: all passed")
