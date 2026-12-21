CXX = g++
CC = gcc
CXXFLAGS = -std=c++17 -Wall -Wextra -DNATIVE_TEST -I../../src -I../../include -I. \
           -I../../lib/openprinttag -I../../lib/opentag3d -I../../lib/tigertag -I../../lib/bambutag
CFLAGS = -std=c11 -DNATIVE_TEST -I../../lib/openprinttag -I../../lib/opentag3d

OPT_OBJS = openprinttag_lib.o cbor_native.o
OT3D_OBJS = opentag3d_lib.o
HTCW_INC = -I../../lib/htcw_bits -I../../lib/htcw_io/src -I../../lib/htcw_json/src

PYTHON ?= python3
FWB_SRCS = test_firmware_build.cpp ../../src/FirmwareBuildInfo.cpp
FWB_DEPS = $(FWB_SRCS) ../../src/FirmwareBuildInfo.h
FWB_VARIANTS = test_firmware_build test_firmware_build_xiao test_firmware_build_c6 \
               test_firmware_build_c5 test_firmware_build_c3 \
               test_firmware_build_s3devkitc test_firmware_build_s3devkitc_bambu \
               test_firmware_build_s3zero

# ArduinoJson is fetched by PlatformIO, so it is only there after a firmware
# build. Without it (the CI native job) the one test that needs the real JSON
# parser is skipped and says so.
ARDUINOJSON_SRC ?= $(firstword $(wildcard ../../.pio/libdeps/*/ArduinoJson/src))

.PHONY: all clean test test_deduction_manager_compile test_bambu_config_request test_spoolman_pick_stamp bambu_screen_preview

all: test_deduction_tracker test_deduction_manager_compile test_raw_write_sidecar test_printer_manager test_opt_ndef_bounds test_diagnostics test_tft_landscape_layout test_tft_panel_curve test_tigertag_parser test_bambutag_parser test_write_uid_guard test_cc_sizing test_spool_cache test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot test_bambu_gcode_usage test_bambu_tray test_bambu_usage_tracker test_bambu_config_rules test_bambu_inflate test_bambu_zip test_bambu_download_rules test_bambu_link_status test_bambu_json_scan test_bambu_report test_bambu_print_monitor test_bambu_tray_links test_bambu_link_store test_bambu_spool_shares test_bambu_print_follow test_bambu_spool_notes test_bambu_match $(FWB_VARIANTS) test_bambu_screen_layout test_spoolman_weight test_deduction_hold_back test_bambu_frame_loss test_spoolman_tags test_spoolman_scan_ping

openprinttag_lib.o: ../../lib/openprinttag/openprinttag_lib.c
	$(CC) $(CFLAGS) -c -o $@ $<

cbor_native.o: ../../lib/openprinttag/cbor_native.c
	$(CC) $(CFLAGS) -c -o $@ $<

opentag3d_lib.o: ../../lib/opentag3d/opentag3d_lib.c ../../lib/opentag3d/opentag3d_lib.h ../../lib/opentag3d/opentag3d_v1_map.h ../../lib/opentag3d/opentag3d_v2_map.h
	$(CC) $(CFLAGS) -c -o $@ $<

test_printer_manager: test_printer_manager.cpp native_stubs.cpp MockPrinterStrategy.h test_helpers.h ../../src/IPrinterStrategy.h ../../src/PrinterManager.cpp $(OPT_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ test_printer_manager.cpp native_stubs.cpp $(OPT_OBJS)

test_opt_ndef_bounds: test_opt_ndef_bounds.c $(OPT_OBJS)
	$(CC) $(CFLAGS) -o $@ test_opt_ndef_bounds.c $(OPT_OBJS)

test_diagnostics: test_diagnostics.cpp ../../src/DiagnosticsUtil.cpp ../../src/DiagnosticsUtil.h ../../src/DiagnosticsTypes.h
	$(CXX) $(CXXFLAGS) -o $@ test_diagnostics.cpp ../../src/DiagnosticsUtil.cpp

test_tft_landscape_layout: test_tft_landscape_layout.cpp ../../src/TFTLandscapeLayout.cpp ../../src/TFTLandscapeLayout.h
	$(CXX) $(CXXFLAGS) -o $@ test_tft_landscape_layout.cpp ../../src/TFTLandscapeLayout.cpp

test_tft_panel_curve: test_tft_panel_curve.cpp ../../src/TFTPanelCurve.h
	$(CXX) $(CXXFLAGS) -o $@ test_tft_panel_curve.cpp

test_tigertag_parser: test_tigertag_parser.cpp ../../lib/tigertag/TigerTagParser.cpp ../../lib/tigertag/TigerTagParser.h
	$(CXX) $(CXXFLAGS) -o $@ test_tigertag_parser.cpp ../../lib/tigertag/TigerTagParser.cpp

test_bambutag_parser: test_bambutag_parser.cpp ../../lib/bambutag/BambuTagParser.cpp ../../lib/bambutag/BambuTagParser.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambutag_parser.cpp ../../lib/bambutag/BambuTagParser.cpp

test_deduction_tracker: test_deduction_tracker.cpp ../../src/DeductionTracker.h ../../src/DeductionPolicy.h
	$(CXX) $(CXXFLAGS) -o $@ test_deduction_tracker.cpp

test_deduction_manager_compile: ../../src/DeductionManager.cpp ../../src/DeductionManager.h
	$(CXX) $(CXXFLAGS) -fsyntax-only ../../src/DeductionManager.cpp

test_raw_write_sidecar: test_raw_write_sidecar.cpp ../../include/platform/NativePlatform.h ../../src/NFCWriteTypes.h ../../src/RawWriteSlot.h ../../src/NFCManager.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_raw_write_sidecar.cpp

test_write_uid_guard: test_write_uid_guard.cpp ../../src/WriteUidGuard.h
	$(CXX) $(CXXFLAGS) -o $@ test_write_uid_guard.cpp

test_cc_sizing: test_cc_sizing.cpp ../../src/NFCTypes.h
	$(CXX) $(CXXFLAGS) -o $@ test_cc_sizing.cpp

test_spool_cache: test_spool_cache.cpp ../../src/SpoolCacheJson.h
	$(CXX) $(CXXFLAGS) -o $@ test_spool_cache.cpp

test_spoolman_weight: test_spoolman_weight.cpp ../../src/SpoolmanWeight.h
	$(CXX) $(CXXFLAGS) -o $@ test_spoolman_weight.cpp

test_deduction_hold_back: test_deduction_hold_back.cpp ../../src/DeductionHoldBack.h ../../src/DeductionTracker.h
	$(CXX) $(CXXFLAGS) -o $@ test_deduction_hold_back.cpp

test_bambu_frame_loss: test_bambu_frame_loss.cpp ../../src/BambuFrameLoss.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_frame_loss.cpp

test_opentag3d_runner: test_opentag3d_runner.c $(OT3D_OBJS)
	$(CC) $(CFLAGS) -I../../lib/opentag3d -o $@ test_opentag3d_runner.c $(OT3D_OBJS)

test_opentag3d_mfi_load: test_opentag3d_mfi_load.c $(OT3D_OBJS)
	$(CC) $(CFLAGS) -I../../lib/opentag3d -o $@ test_opentag3d_mfi_load.c $(OT3D_OBJS)

test_raw_write_slot: test_raw_write_slot.cpp ../../src/RawWriteSlot.h ../../src/RequestId.h
	$(CXX) $(CXXFLAGS) -pthread -o $@ test_raw_write_slot.cpp

io_stream.o: ../../lib/htcw_io/src/source/io_stream.cpp
	$(CXX) $(CXXFLAGS) $(HTCW_INC) -w -c -o $@ $<

test_spoolman_tags: test_spoolman_tags.cpp io_stream.o ../../src/SpoolmanTags.h ../../src/SpoolListWalker.h ../../src/JsonPullValues.h ../../src/SpoolmanTagLink.h
	$(CXX) $(CXXFLAGS) $(HTCW_INC) -o $@ test_spoolman_tags.cpp io_stream.o

test_spoolman_scan_ping: test_spoolman_scan_ping.cpp ../../src/SpoolmanScanPing.h ../../src/SpoolmanTags.h
	$(CXX) $(CXXFLAGS) -o $@ test_spoolman_scan_ping.cpp

test_ndef_mime_builder: test_ndef_mime_builder.cpp ../../src/NdefMimeBuilder.h
	$(CXX) $(CXXFLAGS) -o $@ test_ndef_mime_builder.cpp

test_firmware_build: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DEXPECT_BOARD=\"esp32dev\" -o $@ $(FWB_SRCS)

test_firmware_build_xiao: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_C6=1 -DBOARD_SEEED_XIAO_ESP32_C6=1 -DEXPECT_BOARD=\"seeed_xiao_esp32c6\" -o $@ $(FWB_SRCS)

test_firmware_build_c6: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_C6=1 -DEXPECT_BOARD=\"esp32c6\" -o $@ $(FWB_SRCS)

test_firmware_build_c5: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_C5=1 -DEXPECT_BOARD=\"esp32c5\" -o $@ $(FWB_SRCS)

test_firmware_build_c3: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_C3=1 -DEXPECT_BOARD=\"esp32c3\" -o $@ $(FWB_SRCS)

test_firmware_build_s3devkitc: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_S3=1 -DBOARD_S3_DEVKITC=1 -DEXPECT_BOARD=\"esp32s3devkitc\" -o $@ $(FWB_SRCS)

# Same flags as [env:esp32s3devkitc_bambu]: the plain S3 board flags stay set.
test_firmware_build_s3devkitc_bambu: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_S3=1 -DBOARD_S3_DEVKITC=1 -DBOARD_HAS_PSRAM=1 -DSPOOLSENSE_BAMBU=1 -DEXPECT_BOARD=\"esp32s3devkitc_bambu\" -o $@ $(FWB_SRCS)

test_firmware_build_s3zero: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_S3=1 -DBOARD_S3_ZERO=1 -DEXPECT_BOARD=\"esp32s3zero\" -o $@ $(FWB_SRCS)

test_bambu_gcode_usage: test_bambu_gcode_usage.cpp ../../src/BambuGcodeUsage.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_gcode_usage.cpp

test_bambu_tray: test_bambu_tray.cpp ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_tray.cpp

test_bambu_usage_tracker: test_bambu_usage_tracker.cpp ../../src/BambuUsageTracker.h ../../src/BambuFeedSwaps.h ../../src/BambuGcodeUsage.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_usage_tracker.cpp

test_bambu_config_rules: test_bambu_config_rules.cpp ../../src/BambuConfigRules.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_config_rules.cpp

test_bambu_link_status: test_bambu_link_status.cpp ../../src/BambuLinkStatus.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_link_status.cpp

test_bambu_inflate: test_bambu_inflate.cpp bambu_inflate_vectors.h ../../src/BambuInflate.h ../../src/BambuCrc32.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_inflate.cpp

test_bambu_zip: test_bambu_zip.cpp bambu_zip_vectors.h ../../src/BambuZip.h ../../src/BambuInflate.h ../../src/BambuCrc32.h ../../src/BambuGcodeUsage.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_zip.cpp

test_bambu_download_rules: test_bambu_download_rules.cpp ../../src/BambuDownloadRules.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_download_rules.cpp

test_bambu_json_scan: test_bambu_json_scan.cpp ../../src/BambuJsonScan.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_json_scan.cpp

test_bambu_report: test_bambu_report.cpp ../../src/BambuReport.h ../../src/BambuJsonScan.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_report.cpp

test_bambu_print_monitor: test_bambu_print_monitor.cpp ../../src/BambuPrintMonitor.h ../../src/BambuReport.h ../../src/BambuJsonScan.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_print_monitor.cpp

test_bambu_config_request: test_bambu_config_request.cpp ../../src/BambuConfigRequest.h ../../src/BambuConfigRules.h
ifneq ($(ARDUINOJSON_SRC),)
	$(CXX) $(CXXFLAGS) -I$(ARDUINOJSON_SRC) -o test_bambu_config_request_runner test_bambu_config_request.cpp
	@./test_bambu_config_request_runner
else
	@echo "SKIPPED test_bambu_config_request: ArduinoJson not found, run a pio build first"
endif

test_spoolman_pick_stamp: test_spoolman_pick_stamp.cpp ../../src/SpoolmanPickStamp.h ../../src/SpoolmanTags.h
ifneq ($(ARDUINOJSON_SRC),)
	$(CXX) $(CXXFLAGS) -I$(ARDUINOJSON_SRC) -o test_spoolman_pick_stamp_runner test_spoolman_pick_stamp.cpp
	@./test_spoolman_pick_stamp_runner
else
	@echo "SKIPPED test_spoolman_pick_stamp: ArduinoJson not found, run a pio build first"
endif

test_bambu_tray_links: test_bambu_tray_links.cpp ../../src/BambuTrayLinks.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_tray_links.cpp

test_bambu_link_store: test_bambu_link_store.cpp ../../src/BambuLinkStore.h ../../src/BambuTrayLinks.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_link_store.cpp

test_bambu_spool_shares: test_bambu_spool_shares.cpp ../../src/BambuSpoolShares.h ../../src/BambuTrayLinks.h ../../src/BambuUsageTracker.h ../../src/BambuFeedSwaps.h ../../src/BambuGcodeUsage.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_spool_shares.cpp

test_bambu_print_follow: test_bambu_print_follow.cpp ../../src/BambuFeedSwaps.h ../../src/BambuPrintMonitor.h ../../src/BambuReport.h ../../src/BambuJsonScan.h ../../src/BambuSpoolShares.h ../../src/BambuTrayLinks.h ../../src/BambuUsageTracker.h ../../src/BambuGcodeUsage.h ../../src/BambuTray.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_print_follow.cpp

test_bambu_spool_notes: test_bambu_spool_notes.cpp ../../src/BambuSpoolNotes.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_spool_notes.cpp

test_bambu_match: test_bambu_match.cpp ../../src/BambuMatch.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_match.cpp

test_bambu_screen_layout: test_bambu_screen_layout.cpp ../../src/BambuScreen.h ../../src/BambuScreenLayout.h ../../src/BambuScreenTypes.h
	$(CXX) $(CXXFLAGS) -o $@ test_bambu_screen_layout.cpp

# Not part of `test`: draws example states of the Bambu screen into PNGs to look at.
bambu_screen_preview_bin: bambu_screen_preview.cpp ../../src/BambuScreen.h ../../src/BambuScreenLayout.h ../../src/BambuScreenTypes.h
	$(CXX) $(CXXFLAGS) -o $@ bambu_screen_preview.cpp

bambu_screen_preview: bambu_screen_preview_bin
	@mkdir -p bambu_screen_preview_out
	@./bambu_screen_preview_bin bambu_screen_preview_out > /dev/null
	@$(PYTHON) -B bambu_screen_preview.py bambu_screen_preview_out

test: test_deduction_tracker test_deduction_manager_compile test_raw_write_sidecar test_printer_manager test_opt_ndef_bounds test_diagnostics test_tft_landscape_layout test_tft_panel_curve test_tigertag_parser test_bambutag_parser test_write_uid_guard test_cc_sizing test_spool_cache test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot test_bambu_gcode_usage test_bambu_tray test_bambu_usage_tracker test_bambu_config_rules test_bambu_inflate test_bambu_zip test_bambu_download_rules test_bambu_link_status test_bambu_json_scan test_bambu_report test_bambu_print_monitor $(FWB_VARIANTS) test_bambu_tray_links test_bambu_link_store test_bambu_spool_shares test_bambu_print_follow test_bambu_spool_notes test_bambu_match test_bambu_screen_layout test_spoolman_weight test_deduction_hold_back test_bambu_frame_loss test_spoolman_tags test_spoolman_scan_ping
	@echo ""
	@echo "=== Running PrinterManager tests ==="
	@./test_printer_manager
	@echo ""
	@echo "=== Running openprinttag NDEF bounds tests ==="
	@./test_opt_ndef_bounds
	@echo ""
	@echo "=== Running Diagnostics tests ==="
	@./test_diagnostics
	@echo ""
	@echo "=== Running Landscape layout tests ==="
	@./test_tft_landscape_layout
	@./test_tft_panel_curve
	@echo ""
	@echo "=== Running TigerTag parser tests ==="
	@./test_tigertag_parser
	@echo ""
	@echo "=== Running Bambu parser tests ==="
	@./test_bambutag_parser
	@echo ""
	@echo "=== Running deduction tracker tests ==="
	@./test_deduction_tracker
	@echo ""
	@echo "=== Running raw write sidecar tests ==="
	@./test_raw_write_sidecar
	@echo ""
	@echo "=== Running write UID guard tests ==="
	@./test_write_uid_guard
	@echo ""
	@echo "=== Running CC sizing tests ==="
	@./test_cc_sizing
	@echo ""
	@echo "=== Running spool cache JSON tests ==="
	@./test_spool_cache
	@echo ""
	@echo "=== Running Spoolman weight tests ==="
	@./test_spoolman_weight
	@./test_deduction_hold_back
	@./test_bambu_frame_loss
	@echo ""
	@echo "=== Running OpenTag3D parser tests ==="
	@./test_opentag3d_runner
	@echo ""
	@echo "=== Running OpenTag3D MFI load boundary tests ==="
	@./test_opentag3d_mfi_load
	@echo ""
	@echo "=== Running NDEF MIME builder tests ==="
	@./test_ndef_mime_builder
	@echo ""
	@echo "=== Running raw write slot tests ==="
	@./test_raw_write_slot
	@echo ""
	@echo "=== Running Bambu direct mode tests ==="
	@./test_bambu_gcode_usage
	@./test_bambu_tray
	@./test_bambu_usage_tracker
	@./test_bambu_config_rules
	@./test_bambu_inflate
	@./test_bambu_link_status
	@./test_bambu_zip
	@./test_bambu_download_rules
	@./test_bambu_json_scan
	@./test_bambu_report
	@./test_bambu_print_monitor
	@$(MAKE) --no-print-directory test_bambu_config_request
	@./test_bambu_tray_links
	@./test_bambu_link_store
	@./test_bambu_spool_shares
	@./test_bambu_print_follow
	@./test_bambu_spool_notes
	@./test_bambu_match
	@./test_bambu_screen_layout
	@echo ""
	@echo "=== Running firmware build info tests ==="
	@./test_firmware_build
	@./test_firmware_build_xiao
	@./test_firmware_build_c6
	@./test_firmware_build_c5
	@./test_firmware_build_c3
	@./test_firmware_build_s3devkitc
	@./test_firmware_build_s3devkitc_bambu
	@./test_firmware_build_s3zero
	@echo ""
	@echo "=== Running git commit bake tests ==="
	@$(PYTHON) -B test_bake_git_commit.py
	@echo ""
	@echo "=== Running build script tests ==="
	@$(PYTHON) -B test_gen_gzip_assets.py
	@$(PYTHON) -B test_check_flash_budget.py
	@$(PYTHON) -B test_bambu_page_rules.py
	@$(PYTHON) -B test_link_only_page.py
	@echo ""
	@echo "=== Running Spoolman native tag tests ==="
	@./test_spoolman_tags
	@echo ""
	@echo "=== Running Spoolman scan report tests ==="
	@./test_spoolman_scan_ping
	@$(MAKE) --no-print-directory test_spoolman_pick_stamp
	@echo ""

clean:
	rm -f test_printer_manager test_opt_ndef_bounds test_diagnostics \
	      test_tft_landscape_layout test_tft_panel_curve test_tigertag_parser test_bambutag_parser \
	      test_deduction_tracker test_raw_write_sidecar test_write_uid_guard test_cc_sizing test_spool_cache test_spoolman_weight test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot test_bambu_gcode_usage test_bambu_tray test_bambu_usage_tracker test_bambu_config_rules test_bambu_inflate test_bambu_zip test_bambu_download_rules test_bambu_link_status test_bambu_json_scan test_bambu_report test_bambu_print_monitor $(FWB_VARIANTS) *.o test_bambu_config_request_runner test_bambu_tray_links test_bambu_link_store test_bambu_spool_shares test_bambu_print_follow test_bambu_spool_notes test_bambu_match test_bambu_screen_layout test_deduction_hold_back test_bambu_frame_loss test_spoolman_tags test_spoolman_scan_ping test_spoolman_pick_stamp_runner bambu_screen_preview_bin
