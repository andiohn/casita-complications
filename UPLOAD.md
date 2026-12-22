# Putting this on GitHub

Two ways. Pick one.

---

## Option A — the web uploader (no git, ~3 minutes)

1. Go to <https://github.com/new>.
2. **Repository name:** `casita-complications` (any name works, but the settings
   URL in step 8 uses it). **Visibility:** Public. Do **not** tick "Add a README".
3. Click **Create repository**.
4. On the empty repo page click **uploading an existing file**.
5. Unzip `casita-complications.zip` on your computer. Open the
   `casita-complications` folder, select **everything inside it** (including the
   `.github` folder — on macOS press Cmd+Shift+. to see hidden files), and drag
   it into the browser.
6. In the commit box type `Initial commit` and click **Commit changes**.
7. **Settings → Pages → Source: Deploy from a branch → Branch: `main`, folder
   `/ (root)` → Save.**
8. Wait ~1 minute, then open
   `https://YOUR-USER.github.io/casita-complications/config.html`.
   If it loads, the settings page is live.
9. Edit `src/pkjs/index.js` on GitHub (pencil icon), find the line
   `var CONFIG_URL = 'https://YOUR-GITHUB-USER.github.io/casita-complications/config.html';`
   and put your real address in. Commit.
10. **Actions** tab → the *Build* workflow runs and leaves a `pbw` artifact you
    can download. (Or build locally, see the README.)

---

## Option B — git from the command line

```sh
# 1. create an empty repo at https://github.com/new, then:
cd casita-complications
git init
git add .
git commit -m "Casita Complications: complication slots, seconds, Home Assistant"
git branch -M main
git remote add origin https://github.com/YOUR-USER/casita-complications.git
git push -u origin main
```

Then do steps 7–10 above.

---

## After it is up

* **Settings page:** Settings → Pages. The URL is
  `https://YOUR-USER.github.io/REPO-NAME/config.html`. Put that exact URL in
  `CONFIG_URL` in `src/pkjs/index.js` and rebuild, or the watch's settings
  button opens a dead link.
* **Builds:** `.github/workflows/build.yml` installs the Pebble SDK and builds
  the `.pbw` on every push. Download it from the run's *Artifacts* section.
* **Local build:** `pip install pebble-tool && pebble sdk install latest && pebble build`
  → `build/casita-complications.pbw`.
* **Install on the watch:** `pebble install --cloudpebble` after `pebble login`,
  with Developer Connection enabled in the Pebble app.

## If you would rather not publish a settings page

The watchface works without one: it uses the default layout (three slots top and
bottom, seconds off) and the `auto` slot mode, which follows your preferred
complications from the Pebble app. You only need Pages for the custom settings
page and the Home Assistant fields.
