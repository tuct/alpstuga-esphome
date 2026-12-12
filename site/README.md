# The documentation site

[tuct.github.io/alpstuga-esphome](https://tuct.github.io/alpstuga-esphome/), built with
[Starlight](https://starlight.astro.build/) from the markdown in this repo:
the README is the home page, and the pages in `docs/` are its other pages.
Write the pages where they are.

- `config.json`: the site's title and description, the logo, the picture
  shared links show, the menu, and the pages that stay on GitHub (`offsite`).
- `prepare.py` copies the pages and the images they use into the Starlight
  project, rewrites their links to the site's URLs, and writes the menu
  (`sidebar.json`). `python site/prepare.py check` checks the links after a build.
- `astro.config.mjs` and `src/styles/custom.css`: the site's settings and look.
- `.github/workflows/pages.yml` builds it for every pull request that touches
  the docs, and publishes it from `main`.

To see it locally (Python 3 and Node 22):

```sh
python site/prepare.py
cd site && npm ci && npm run dev
```
