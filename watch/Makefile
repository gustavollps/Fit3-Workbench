.PHONY: test accent-font
test:
	mkdir -p ../build/watch
	python3 tests/home_icons_test.py
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/home_layout_test tests/home_layout_test.c
	../build/watch/home_layout_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/control_test tests/control_test.c
	../build/watch/control_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/sets_test tests/sets_test.c
	../build/watch/sets_test
	$(CC) -std=c99 -Wall -Wextra -Werror -Wno-unused-function -o ../build/watch/setsresident_test tests/setsresident_test.c
	../build/watch/setsresident_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/setssaved_test tests/setssaved_test.c
	../build/watch/setssaved_test
	$(CC) -std=c99 -D_GNU_SOURCE -Wall -Wextra -Werror -o ../build/watch/level_test tests/level_test.c -lm
	../build/watch/level_test
	$(CC) -std=c99 -D_GNU_SOURCE -Wall -Wextra -Werror -o ../build/watch/gesture_test tests/gesture_test.c -lm
	../build/watch/gesture_test
	python3 -I tests/gesture_report_test.py
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/notice_test tests/notice_test.c
	../build/watch/notice_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/noticedump_test tests/noticedump_test.c
	../build/watch/noticedump_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/whatsapp_notices_test tests/whatsapp_notices_test.c
	../build/watch/whatsapp_notices_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/ntfy_notices_test tests/ntfy_notices_test.c
	../build/watch/ntfy_notices_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/wa_handoff_test tests/wa_handoff_test.c
	../build/watch/wa_handoff_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/callname_test tests/callname_test.c
	../build/watch/callname_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/reply_test tests/reply_test.c
	../build/watch/reply_test
	python3 -I tests/kbd_dict_test.py
	python3 -I make_kbd_dict.py --quiet --out ../build/kbd_ptbr.dic
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/kbd_dict_test tests/kbd_dict_test.c
	../build/watch/kbd_dict_test ../build/kbd_ptbr.dic
	python3 -I make_kbd_dict.py --quiet --lang en --out ../build/kbd_en.dic
	../build/watch/kbd_dict_test --en ../build/kbd_en.dic
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/gpspintest_test tests/gpspintest_test.c
	../build/watch/gpspintest_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/ticktest_test tests/ticktest_test.c
	../build/watch/ticktest_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/flagprobe_test tests/flagprobe_test.c
	../build/watch/flagprobe_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/spaceprobe_test tests/spaceprobe_test.c
	../build/watch/spaceprobe_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/fsprobe_test tests/fsprobe_test.c
	../build/watch/fsprobe_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/appdata_test tests/appdata_test.c
	../build/watch/appdata_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/stmfile_test tests/stmfile_test.c
	../build/watch/stmfile_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/flagarm_test tests/flagarm_test.c
	../build/watch/flagarm_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/gpspinchk_test tests/gpspinchk_test.c
	../build/watch/gpspinchk_test
	python3 -I gps_pin/mkpredh.py --check
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/todo_test tests/todo_test.c
	../build/watch/todo_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapprojection_test tests/mapprojection_test.c
	../build/watch/mapprojection_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapdraw_test tests/mapdraw_test.c
	../build/watch/mapdraw_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/btprobe_test tests/btprobe_test.c
	../build/watch/btprobe_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/music_bt_name_test tests/music_bt_name_test.c
	../build/watch/music_bt_name_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/music_bt_records_test tests/music_bt_records_test.c
	../build/watch/music_bt_records_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/btaudio_test tests/btaudio_test.c
	../build/watch/btaudio_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/equalizer_test tests/equalizer_test.c -lm
	../build/watch/equalizer_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/musicsvc_test tests/musicsvc_test.c
	../build/watch/musicsvc_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/music_sync_test tests/music_sync_test.c
	../build/watch/music_sync_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/music_index_test tests/music_index_test.c
	../build/watch/music_index_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/music_fileverify_test tests/music_fileverify_test.c
	../build/watch/music_fileverify_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/musiclists_interop_test tests/musiclists_interop_test.c
	../build/watch/musiclists_interop_test tests/musiclists_interop.hex
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/musichash_test tests/musichash_test.c
	../build/watch/musichash_test tests/musichash_interop.hex
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/heapguard_test tests/heapguard_test.c
	../build/watch/heapguard_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/battlog_test tests/battlog_test.c
	../build/watch/battlog_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/accent_font_test tests/accent_font_test.c
	../build/watch/accent_font_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/kbd_app_test tests/kbd_app_test.c
	../build/watch/kbd_app_test ../build/kbd_ptbr.dic
	python3 -I mapbin.py fixtures ../build/watch/mapfix
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapfile_test tests/mapfile_test.c -lm
	../build/watch/mapfile_test ../build/watch/mapfix
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mappos_test tests/mappos_test.c
	../build/watch/mappos_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapslots_test tests/mapslots_test.c
	../build/watch/mapslots_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapcfg_test tests/mapcfg_test.c
	../build/watch/mapcfg_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapoffline_test tests/mapoffline_test.c
	../build/watch/mapoffline_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapalert_test tests/mapalert_test.c
	../build/watch/mapalert_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapresident_test tests/mapresident_test.c
	../build/watch/mapresident_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapgps_test tests/mapgps_test.c
	../build/watch/mapgps_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/maproute_test tests/maproute_test.c
	../build/watch/maproute_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/mapmode_test tests/mapmode_test.c
	../build/watch/mapmode_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/tile_capability_test tests/tile_capability_test.c
	../build/watch/tile_capability_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/photofile_test tests/photofile_test.c
	../build/watch/photofile_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/readermeta_test tests/readermeta_test.c
	../build/watch/readermeta_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/photojpeg_test tests/photojpeg_test.c
	cd .. && build/watch/photojpeg_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/tapzoom_test tests/tapzoom_test.c
	../build/watch/tapzoom_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/wacache_test tests/wacache_test.c
	../build/watch/wacache_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/ntfycache_test tests/ntfycache_test.c
	../build/watch/ntfycache_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/photocfg_test tests/photocfg_test.c
	../build/watch/photocfg_test
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/camremote_test tests/camremote_test.c
	../build/watch/camremote_test
	python3 -I tests/emu_heap_test.py
	python3 -I tests/tiles_cfg_test.py
	python3 -I tests/sbcpack_test.py
	python3 -I tests/shortcuts_cfg_test.py
	python3 -I tests/opuspack_test.py
	python3 -I tests/f3lb_test.py --write-fixture ../build/watch/f3lb_fixture.bin
	$(CC) -std=c99 -Wall -Wextra -Werror -o ../build/watch/f3lb_loader_test tests/f3lb_loader_test.c
	../build/watch/f3lb_loader_test ../build/watch/f3lb_fixture.bin
	$(CC) -std=gnu99 -O1 -DHAVE_CONFIG_H -Icodec-study/opus_config -Icodec-study/third_party/opus-1.6.1/celt -Icodec-study/third_party/opus-1.6.1/include -Icodec-study \
	  $(addprefix codec-study/third_party/opus-1.6.1/celt/,bands.c celt.c celt_decoder.c celt_lpc.c cwrs.c entcode.c entdec.c entenc.c kiss_fft.c laplace.c mathops.c mdct.c modes.c pitch.c quant_bands.c rate.c vq.c) \
	  tests/opus_glue_test.c -o ../build/watch/opus_glue_test
	../build/watch/opus_glue_test codec-study/tests/vec12.f3oc
	python3 -I tests/sbcpack_test.py --write-fixture ../build/watch/opus_v2.f3sb
	$(CC) -std=gnu99 -O1 -DHAVE_CONFIG_H -DOC_HOST -Wall -Werror -Wno-unused-function -Icodec-study/opus_config -Icodec-study/third_party/opus-1.6.1/celt -Icodec-study/third_party/opus-1.6.1/include -Icodec-study -I../android/app/src/main/cpp/libsbc \
	  $(addprefix codec-study/third_party/opus-1.6.1/celt/,bands.c celt.c celt_decoder.c celt_lpc.c cwrs.c entcode.c entdec.c entenc.c kiss_fft.c laplace.c mathops.c mdct.c modes.c pitch.c quant_bands.c rate.c vq.c) \
	  ../android/app/src/main/cpp/libsbc/sbc.c ../android/app/src/main/cpp/libsbc/bits.c tests/opusengine_test.c -lm -o ../build/watch/opusengine_test
	../build/watch/opusengine_test ../build/watch/opus_v2.f3sb

# Regenerate accent_font_24.h / accent_font_28.h (docs/kbd-font.md); fetches the pinned Roboto zip into ../build/fonts/ unless TTF= names a local copy.
TOOLKIT ?= /opt/fit3-toolkit
accent-font:
	python3 -I make_accent_font.py --toolkit $(TOOLKIT) $(if $(TTF),--ttf $(TTF))
