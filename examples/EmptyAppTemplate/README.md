# EmptyAppTemplate

**Build target:** `EmptyApp`

The bare in-tree skeleton: a `pg::Engine` with an empty setup function, and no game content at all.
`pg::Engine::exec` runs everything else (SDL init, the window, the main loop, the ECS, save-on-close
hooks, and on Android the files from the APK, the orientation and the lifecycle), so a game copied
from here runs on desktop and Android alike (`docs/android.md`). Systems and the first scene go in
the setup function, as `/examples/Chronicle/application.cpp` does.

**Starting a game outside this repository? Use `/templates/quickstart`**: it links against an
installed engine with `find_package(ColumbaEngine)`.
