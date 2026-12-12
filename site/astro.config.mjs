// The documentation site, https://tuct.github.io/<repo>/. Its pages are the
// repo's markdown, copied in by prepare.py; the repo's own settings are in
// config.json. See README.md here.
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';
import { readFileSync } from 'node:fs';

const read = (f) => JSON.parse(readFileSync(new URL(f, import.meta.url)));
const config = read('./config.json');
const sidebar = read('./sidebar.json');
const base = `/${config.repo}`;
const site = 'https://tuct.github.io';
const ogImage = `${site}${base}/${config.ogImage}`;
const logoExt = config.logo.split('.').pop();

export default defineConfig({
  site,
  base,
  integrations: [
    starlight({
      title: config.title,
      description: config.description,
      logo: { src: `./src/assets/logo.${logoExt}`, alt: config.title },
      favicon: `/${config.favicon}`,
      head: [
        { tag: 'meta', attrs: { property: 'og:image', content: ogImage } },
        { tag: 'meta', attrs: { name: 'twitter:card', content: 'summary_large_image' } },
        { tag: 'meta', attrs: { name: 'twitter:image', content: ogImage } },
      ],
      social: [
        { icon: 'github', label: 'GitHub', href: `https://github.com/tuct/${config.repo}` },
        { icon: 'heart', label: 'Support me on Ko-fi', href: 'https://ko-fi.com/P4P721ETB5' },
      ],
      customCss: ['./src/styles/custom.css'],
      sidebar,
      pagination: false,
      lastUpdated: false,
    }),
  ],
});
