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

test:
	./run-ts.sh ./src/tests "${PATTERN}"
	sh ./tools/test-version.sh
	sh ./tools/test-store-ui.sh
	sh ./tools/test-color.sh

# a long seeded stress run: make fuzz FUZZ_SEEDS=2000 (FUZZ_STEPS=300; FUZZ_ONLY=<seed> replays one seed)
fuzz:
	FUZZ_SEEDS=$${FUZZ_SEEDS:-2000} ./run-ts.sh ./src/tests "^Fuzz"

install: build
	kpackagetool6 --type=KWin/Script --install=./package || kpackagetool6 --type=KWin/Script --upgrade=./package
	kpackagetool6 --type=KWin/Effect --install=./effect || kpackagetool6 --type=KWin/Effect --upgrade=./effect

uninstall:
	kpackagetool6 --type=KWin/Script --remove=kiri
	kpackagetool6 --type=KWin/Effect --remove=kiri_animations

package: build
	rm -rf ./kiri-pkg-tmp
	mkdir -p ./kiri-pkg-tmp/kiri_${subst .,_,${VERSION}}
	cp -r ./package ./effect ./effect-cpp ./locale ./po ./kiri-pkg-tmp/kiri_${subst .,_,${VERSION}}/
	cp ./tools/install.sh ./tools/uninstall.sh ./tools/kiri-mode ./tools/kiri-update ./tools/niri2kiri.py ./tools/theme-palette.py ./LICENSE ./README.md ./kiri-pkg-tmp/kiri_${subst .,_,${VERSION}}/
	cp -r ./tools/systemd ./tools/man ./kiri-pkg-tmp/kiri_${subst .,_,${VERSION}}/
	rm -rf ./kiri-pkg-tmp/kiri_${subst .,_,${VERSION}}/effect-cpp/build
	tar -czf ./kiri_${subst .,_,${VERSION}}.tar.gz -C ./kiri-pkg-tmp kiri_${subst .,_,${VERSION}}
	rm -rf ./kiri-pkg-tmp
	rm -f ./kiri_${subst .,_,${VERSION}}.kwinscript
	# the .kwinscript (KDE Store) has no compiled settings page, so it uses KWin's generic one, like install.sh does
	# when kcm_kiri is missing; the Configure button is gone otherwise
	cp -r ./package ./kiri-pkg-tmp
	sed -i 's#kwin/effects/configs/kcm_kiri#kwin/effects/configs/kcm_kwin4_genericscripted#' ./kiri-pkg-tmp/metadata.json
	# it has no effects either: the settings page shows only what works without them, and says where the rest is
	node ./tools/store-config-ui.mjs ./package/contents/ui/config.ui ./kiri-pkg-tmp/contents/ui/config.ui
	# and it knows it is the light version: Edition.qml says so, and the popup that offers the full install comes with its launcher
	sed -i 's#readonly property bool light: false#readonly property bool light: true#' ./kiri-pkg-tmp/contents/ui/Edition.qml
	grep -q 'bool light: true' ./kiri-pkg-tmp/contents/ui/Edition.qml
	mkdir -p ./kiri-pkg-tmp/contents/tools
	cp ./tools/light/install-full.sh ./kiri-pkg-tmp/contents/tools/install-full.sh
	cd ./kiri-pkg-tmp && zip -qr ../kiri_${subst .,_,${VERSION}}.kwinscript .
	rm -rf ./kiri-pkg-tmp

# builds and installs everything on this machine, including the compiled effects
install-all: build
	./tools/install.sh

# the texts of the translations: po/kiri.pot and the merge into po/*.po (translate the new texts, then make build checks them)
i18n:
	./tools/i18n-extract.sh

docs-key-bindings-bbcode:
	@./run-ts.sh ./src/generators/docs/keyBindingsBbcode

docs-key-bindings-markdown:
	@./run-ts.sh ./src/generators/docs/keyBindingsMarkdown

docs-key-bindings-fmt:
	@./run-ts.sh ./src/generators/docs/keyBindingsFmt
