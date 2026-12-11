CXX = g++
CC = gcc
CXXFLAGS = -std=c++17 -Wall -Wextra -DNATIVE_TEST -I../../src -I../../include -I. \
           -I../../lib/openprinttag -I../../lib/opentag3d -I../../lib/tigertag -I../../lib/bambutag
CFLAGS = -std=c11 -DNATIVE_TEST -I../../lib/openprinttag -I../../lib/opentag3d

OPT_OBJS = openprinttag_lib.o cbor_native.o
OT3D_OBJS = opentag3d_lib.o

# ArduinoJson for native tests: the release single header, pinned and checked.
# PlatformIO's copy is not there on a fresh checkout (CI), so fetch it once.
ARDUINOJSON_VERSION = 7.4.3
ARDUINOJSON_SHA256 = ab5fbb8268b846b5f4bc5a5fee11bb2c96f7b8b846f5bef6540afb6a9cc76a5b
ARDUINOJSON_H = .deps/ArduinoJson.h
JSON_CXXFLAGS = -I.deps
JSON_TESTS = test_ha_command_payload

PYTHON ?= python3
FWB_SRCS = test_firmware_build.cpp ../../src/FirmwareBuildInfo.cpp
FWB_DEPS = $(FWB_SRCS) ../../src/FirmwareBuildInfo.h
FWB_VARIANTS = test_firmware_build test_firmware_build_xiao test_firmware_build_c6 \
               test_firmware_build_c5 test_firmware_build_c3 \
               test_firmware_build_s3devkitc test_firmware_build_s3zero

.PHONY: all clean test test_deduction_manager_compile

all: test_deduction_tracker test_deduction_manager_compile test_raw_write_sidecar test_printer_manager test_opt_ndef_bounds test_diagnostics test_tft_landscape_layout test_tigertag_parser test_bambutag_parser test_write_uid_guard test_cc_sizing test_spool_cache test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot $(JSON_TESTS) $(FWB_VARIANTS)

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

test_opentag3d_runner: test_opentag3d_runner.c $(OT3D_OBJS)
	$(CC) $(CFLAGS) -I../../lib/opentag3d -o $@ test_opentag3d_runner.c $(OT3D_OBJS)

test_opentag3d_mfi_load: test_opentag3d_mfi_load.c $(OT3D_OBJS)
	$(CC) $(CFLAGS) -I../../lib/opentag3d -o $@ test_opentag3d_mfi_load.c $(OT3D_OBJS)

test_raw_write_slot: test_raw_write_slot.cpp ../../src/RawWriteSlot.h ../../src/RequestId.h
	$(CXX) $(CXXFLAGS) -pthread -o $@ test_raw_write_slot.cpp

test_ndef_mime_builder: test_ndef_mime_builder.cpp ../../src/NdefMimeBuilder.h
	$(CXX) $(CXXFLAGS) -o $@ test_ndef_mime_builder.cpp

$(ARDUINOJSON_H):
	mkdir -p .deps
	curl -sSLf -o $@.tmp https://github.com/bblanchon/ArduinoJson/releases/download/v$(ARDUINOJSON_VERSION)/ArduinoJson-v$(ARDUINOJSON_VERSION).h
	echo "$(ARDUINOJSON_SHA256)  $@.tmp" | (sha256sum -c - 2>/dev/null || shasum -a 256 -c -)
	mv $@.tmp $@

HA_DEPS = test_ha_command_payload.cpp test_helpers.h ../../src/HACommandPayload.h $(ARDUINOJSON_H)

test_ha_command_payload: $(HA_DEPS)
	$(CXX) $(CXXFLAGS) $(JSON_CXXFLAGS) -o $@ test_ha_command_payload.cpp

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

test_firmware_build_s3zero: $(FWB_DEPS)
	$(CXX) $(CXXFLAGS) -DBOARD_ESP32_S3=1 -DBOARD_S3_ZERO=1 -DEXPECT_BOARD=\"esp32s3zero\" -o $@ $(FWB_SRCS)

test: test_deduction_tracker test_deduction_manager_compile test_raw_write_sidecar test_printer_manager test_opt_ndef_bounds test_diagnostics test_tft_landscape_layout test_tigertag_parser test_bambutag_parser test_write_uid_guard test_cc_sizing test_spool_cache test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot $(JSON_TESTS) $(FWB_VARIANTS)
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
	@echo "=== Running HA command payload tests ==="
	@./test_ha_command_payload
	@echo ""
	@echo "=== Running firmware build info tests ==="
	@./test_firmware_build
	@./test_firmware_build_xiao
	@./test_firmware_build_c6
	@./test_firmware_build_c5
	@./test_firmware_build_c3
	@./test_firmware_build_s3devkitc
	@./test_firmware_build_s3zero
	@echo ""
	@echo "=== Running git commit bake tests ==="
	@$(PYTHON) -B test_bake_git_commit.py
	@echo ""

clean:
	rm -f test_printer_manager test_opt_ndef_bounds test_diagnostics \
	      test_tft_landscape_layout test_tigertag_parser test_bambutag_parser \
	      test_deduction_tracker test_raw_write_sidecar test_write_uid_guard test_cc_sizing test_spool_cache test_opentag3d_runner test_opentag3d_mfi_load test_ndef_mime_builder test_raw_write_slot $(JSON_TESTS) $(FWB_VARIANTS) *.o
	rm -rf .deps
