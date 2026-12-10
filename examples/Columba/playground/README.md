# Script playground

The page that lets a visitor write PgScript and run it in the browser. It is plain files: `local.html` (the
page on its own), `playground.js`, `log.js`, `playground.css`, `runner.html` (the frame the program runs in)
and `samples/`. The site (AstroTest) has its own page that uses the same `playground.js`.

## Build

    make -C em-nothreads ColumbaPlaygroundWeb

This makes `em-nothreads/playground-web`: this folder, without the checks and this README, plus the runner's
`columba.js`, `columba.wasm` and `columba.data`.

## Check it

Needs Chrome and `playwright-core` (`npm install playwright-core` in a scratch folder). From that folder:

    node /path/to/examples/Columba/playground/check.mjs /path/to/em-nothreads/playground-web

Each check prints `ok`, `FAIL` or `SKIP`. The script tests run with `node --test examples/Columba/playground/*.test.mjs`.

## Put it on the site

    rm -rf AstroTest/public/playground && cp -r em-nothreads/playground-web AstroTest/public/playground

Then build the site (`npm run build`) and serve `dist`. `astro dev` cannot run the playground: its dev server
sends COEP headers and no CORS headers, and the sandboxed frame needs CORS. Use the build and a static server.
