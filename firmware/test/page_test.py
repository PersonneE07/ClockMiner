#!/usr/bin/env python3
"""Settings page in a real browser, against the emulator: code gate, filling,
saving, language switch, live screen. Usage: page_test.py <base url> <code>
Prints one line per check, exits 1 if one failed."""
import sys
from playwright.sync_api import sync_playwright

base, code = sys.argv[1], sys.argv[2]
fails = 0


def check(name, ok):
    global fails
    print(("  ok    " if ok else "  ÉCHEC ") + name)
    if not ok:
        fails += 1


with sync_playwright() as p:
    b = p.chromium.launch(executable_path="/usr/bin/google-chrome", args=["--no-sandbox"])
    pg = b.new_page()
    errors = []
    pg.on("pageerror", lambda e: errors.append(str(e)))

    # no code: the gate, then a wrong code is refused
    pg.goto(base + "/")
    pg.wait_for_selector("#gate:not(.hide)", timeout=10000)
    check("page : sans code, demande du code", pg.is_visible("#gc") and not pg.is_visible("#save"))
    pg.goto(base + "/?code=0001")
    pg.wait_for_selector("#gate:not(.hide)", timeout=10000)
    check("page : mauvais code signalé", pg.is_visible("#wrong"))

    # with the code: the form, filled, in English (the default language)
    pg.goto(base + "/?code=" + code)
    pg.wait_for_selector("#f:not(.hide)", timeout=10000)
    heads = pg.eval_on_selector_all("h2", "e => e.map(x => x.textContent)")
    check("page : sections en anglais par défaut", heads[:3] == ["Home Wi-Fi", "Mining", "Clock and weather"])
    check("page : réglages chargés", pg.input_value("#host") != "" and pg.input_value("#port") != "")
    check("page : version affichée", "Installed version" in pg.text_content("#vers"))

    # save a change that applies without restart
    pg.fill("#city", "Nîmes")
    pg.click("#save")
    pg.wait_for_function("document.getElementById('saved').textContent.includes('Saved')", timeout=10000)
    check("page : enregistrement sans redémarrage", "right away" in pg.text_content("#saved"))

    # switch to French and save; the page and the ball follow
    pg.select_option("#lang", "0")
    check("page : passe en français tout de suite", pg.text_content("h2") == "Wi-Fi de la maison")
    pg.click("#save")
    pg.wait_for_function("document.getElementById('saved').textContent.includes('enregistré')", timeout=10000)
    pg.reload()
    pg.wait_for_selector("#f:not(.hide)", timeout=10000)
    check("page : français gardé après rechargement", pg.text_content("h2") == "Wi-Fi de la maison")
    check("page : ville gardée après rechargement", pg.input_value("#city") == "Nîmes")

    # live screen draws something
    pg.click("#scb")
    pg.wait_for_timeout(2500)
    lit = pg.evaluate("""() => { const c = document.getElementById('scr').getContext('2d');
        const d = c.getImageData(0, 0, 240, 240).data; let n = 0;
        for (let i = 0; i < d.length; i += 4) if (d[i] + d[i+1] + d[i+2] > 60) n++; return n; }""")
    check("page : écran en direct dessiné", lit > 10000)
    pg.click("#scb")

    # back to English for the next runs
    pg.select_option("#lang", "1")
    pg.fill("#city", "Lyon")
    pg.click("#save")
    pg.wait_for_timeout(1500)
    check("page : aucune erreur JavaScript", not errors)
    b.close()

sys.exit(1 if fails else 0)
