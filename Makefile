VERSION = $(shell grep '"Version":' ./package/metadata.json | grep -o '[0-9\.]*')

.PHONY: *

build: lint test
	pnpm exec tsc -p ./src/main --outFile ./package/contents/code/main.js
	mkdir -p ./package/contents/config
	./run-ts.sh ./src/generators/config > ./package/contents/config/main.xml
	./tools/i18n-check.sh
	./tools/i18n-build.sh ./locale

npm-install:
	pnpm install --ignore-scripts

lint: npm-install
	pnpm exec eslint ./src

lint-fix: npm-install
	pnpm exec eslint ./src --fix

test: theme-test check-config-ui
	./run-ts.sh ./src/tests "${PATTERN}"
	sh ./tools/test-version.sh
	sh ./tools/test-store-ui.sh
	sh ./tools/test-color.sh

# config.ui is generated from the definitions; fail if the checked-in page drifted
check-config-ui:
	@tmp=$$(mktemp); trap 'rm -f "$$tmp"' EXIT; \
	python3 tools/gen_config_ui.py "$$tmp" >/dev/null; \
	diff -u package/contents/ui/config.ui "$$tmp"

# pure/isolated theme checks: no running Plasma/KWin session needed
theme-test:
	bash ./tools/test-theme-kde.sh
	python3 ./tools/test-theme-gtk.py
	python3 ./tools/test-theme-integrate.py
	python3 ./tools/test-theme-design.py
	python3 ./tools/test-theme-layer.py

# a long seeded stress run: make fuzz FUZZ_SEEDS=2000 (FUZZ_STEPS=300; FUZZ_ONLY=<seed> replays one seed)
fuzz:
	FUZZ_SEEDS=$${FUZZ_SEEDS:-2000} ./run-ts.sh ./src/tests "^Fuzz"

install: build
	kpackagetool6 --type=KWin/Script --install=./package || kpackagetool6 --type=KWin/Script --upgrade=./package
	kpackagetool6 --type=KWin/Effect --install=./effect || kpackagetool6 --type=KWin/Effect --upgrade=./effect

uninstall:
	kpackagetool6 --type=KWin/Script --remove=klass
	kpackagetool6 --type=KWin/Effect --remove=klass_animations

package: build
	rm -rf ./klass-pkg-tmp
	mkdir -p ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}
	cp -r ./package ./effect ./effect-cpp ./locale ./po ./darkly-fork ./extras ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}/
	cp ./tools/install.sh ./tools/uninstall.sh ./tools/klass-mode ./tools/klass-update ./tools/niri2klass.py ./tools/theme-palette.py ./tools/theme-colorscheme.py ./tools/theme-integrate.py ./tools/theme-effective.py ./tools/theme-kitty.py ./tools/theme-desktoptheme.py ./tools/theme-kde.py ./tools/theme-gtk.py ./tools/theme-tokens.py ./tools/glass-yapfast-theme.json ./tools/steam-theme.css ./tools/klass-theme-auto ./tools/klass ./LICENSE ./README.md ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}/
	cp -r ./tools/systemd ./tools/man ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}/
	rm -rf ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}/effect-cpp/build ./klass-pkg-tmp/klass_${subst .,_,${VERSION}}/darkly-fork/build
	tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -C ./klass-pkg-tmp -cf - klass_${subst .,_,${VERSION}} | gzip -9n > ./klass_${subst .,_,${VERSION}}.tar.gz
	rm -rf ./klass-pkg-tmp
	rm -f ./klass_${subst .,_,${VERSION}}.kwinscript
	# the .kwinscript (KDE Store) has no compiled settings page, so it uses KWin's generic one, like install.sh does
	# when kcm_klass is missing; the Configure button is gone otherwise
	cp -r ./package ./klass-pkg-tmp
	sed -i 's#kwin/effects/configs/kcm_klass#kwin/effects/configs/kcm_kwin4_genericscripted#' ./klass-pkg-tmp/metadata.json
	# it has no effects either: the settings page shows only what works without them, and says where the rest is
	node ./tools/store-config-ui.mjs ./package/contents/ui/config.ui ./klass-pkg-tmp/contents/ui/config.ui
	# and it knows it is the light version: Edition.qml says so, and the popup that offers the full install comes with its launcher
	sed -i 's#readonly property bool light: false#readonly property bool light: true#' ./klass-pkg-tmp/contents/ui/Edition.qml
	grep -q 'bool light: true' ./klass-pkg-tmp/contents/ui/Edition.qml
	mkdir -p ./klass-pkg-tmp/contents/tools
	cp ./tools/light/install-full.sh ./klass-pkg-tmp/contents/tools/install-full.sh
	find ./klass-pkg-tmp -exec touch -h -d '1980-01-01 00:00:00 UTC' {} +
	(cd ./klass-pkg-tmp && find . -mindepth 1 -printf '%P\n' | LC_ALL=C sort | zip -X -q -@ ../klass_${subst .,_,${VERSION}}.kwinscript)
	rm -rf ./klass-pkg-tmp

# builds and installs everything on this machine, including the compiled effects
install-all: build
	./tools/install.sh

# the texts of the translations: po/klass.pot and the merge into po/*.po (translate the new texts, then make build checks them)
i18n:
	./tools/i18n-extract.sh

docs-key-bindings-bbcode:
	@./run-ts.sh ./src/generators/docs/keyBindingsBbcode

docs-key-bindings-markdown:
	@./run-ts.sh ./src/generators/docs/keyBindingsMarkdown

docs-key-bindings-fmt:
	@./run-ts.sh ./src/generators/docs/keyBindingsFmt
