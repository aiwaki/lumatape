Русский · English: README.en.txt

Это кадры тестовой сцены, полученные через GLSL и Mac CGL при интенсивности
100%. Они используются в архивной панели и в образцах в настройках LumaTape.
Команда sh desktop/scripts/export-samples.sh из корня проекта сохраняет
оригинал и все сочетания пяти пресетов и трёх форм в desktop/tray-assets/samples
в формате WebP без потерь. Для экспорта нужен cwebp. Для запуска готового
приложения он не нужен.

Повторное получение исходных изображений:
LUMATAPE_SHADER_OUTPUT=artifacts/macos-ux-validation/regression sh scripts/validate-shaders-macos.sh

polish-<preset>-<shape>.png соответствует здешнему <preset>-<shape>.png;
original.png получен из vhs-tape-native-original.png. CRT Classic и Soft TV
обновлялись с учётом масштаба Full-рендера. Subtle CRT и оба VHS-пресета/формы
побайтно совпадают с прежними изображениями. Локальные результаты и A/B-сравнения:
artifacts/macos-ux-validation/summary.json и demo-fixture-updates.json. Значения
параметров пресетов не менялись. Эти локальные артефакты не входят в публичный комплект.
