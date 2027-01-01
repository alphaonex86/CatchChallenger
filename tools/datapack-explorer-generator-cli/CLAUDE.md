# datapack-explorer-generator-cli — rules

* **No JavaScript, in no page** (owner): the site is read over TOR/I2P, whose browsers have none. Plain HTML + CSS only.
* The page of every city shows its view by day and by night (`map2png --night=city` writes `<map>-night.png`, same light as the clients).
* `check-explorer.py <output>` checks both, and that the menu links no missing page.
* **Every page reads on a phone (360 px) and on a desktop**: `check-view.py <output> <web site>` opens them all in a headless Firefox (page wider than the screen, things drawn over each other, missing image); `--shots=<dir> <page>...` to look at them. The phone rules are the `<style>` of `template.html`.
* `test/testingtools.py` runs both checks on the site of one town, `deploy.sh website` on the whole site before the upload.
