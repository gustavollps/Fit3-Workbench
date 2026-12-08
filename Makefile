.PHONY: image check shell android watch
image:
	docker compose build
check:
	./scripts/dev bash scripts/check
shell:
	./scripts/dev bash
android:
	./scripts/bundle-f3x
	./scripts/dev gradle -p android --no-daemon --max-workers=2 --offline testDebugUnitTest assembleDebug
watch:
	./scripts/dev bash -c 'make -C watch test && python3 watch/build.py --toolkit /opt/fit3-toolkit --out build/watch/home_controls.f3x'
