// OTA download guard tests (#366): a short Update.write(), a download that
// ends before its Content-Length, and a silent connection must each fail the
// update instead of reaching Update.end().
#include "test_helpers.h"
#include "platform/NativePlatform.h"
#include "OtaChunkGuard.h"
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>

static const char* g_sourcePath = "../../src/WebServerManager.cpp";
static const char* g_headerPath = "../../src/WebServerManager.h";

static std::string readFile(const char* path) {
    std::ifstream input(path);
    std::ostringstream contents;
    contents << input.rdbuf();
    return contents.str();
}

static std::string functionBody(const std::string& source, const char* signature) {
    size_t start = source.find(signature);
    if (start == std::string::npos) return {};
    size_t open = source.find('{', start);
    if (open == std::string::npos) return {};
    int depth = 0;
    for (size_t i = open; i < source.size(); ++i) {
        if (source[i] == '{') ++depth;
        if (source[i] == '}' && --depth == 0) return source.substr(open, i - open + 1);
    }
    return {};
}

static size_t countOf(const std::string& text, const char* needle) {
    size_t count = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) {
        ++count;
    }
    return count;
}

// True when every needle is found, each one after the end of the previous.
static bool appearInOrder(const std::string& text, std::initializer_list<const char*> needles) {
    size_t pos = 0;
    for (const char* needle : needles) {
        pos = text.find(needle, pos);
        if (pos == std::string::npos) return false;
        pos += strlen(needle);
    }
    return true;
}

static bool test_write_accepted_requires_exact_count() {
    TEST_ASSERT(otaWriteAccepted(1024, 1024));
    TEST_ASSERT(otaWriteAccepted(1, 1));
    TEST_ASSERT(!otaWriteAccepted(0, 1024));
    TEST_ASSERT(!otaWriteAccepted(512, 1024));
    TEST_ASSERT(!otaWriteAccepted(1023, 1024));
    TEST_ASSERT(!otaWriteAccepted(1025, 1024));
    return true;
}

// "Anything other than n" means a zero-length chunk that wrote zero bytes is
// accepted; this also pins exact equality at the zero boundary.
static bool test_write_accepted_zero_chunk() {
    TEST_ASSERT(otaWriteAccepted(0, 0));
    return true;
}

static bool test_complete_when_length_matches() {
    TEST_ASSERT(otaDownloadIsComplete(1000, 1000));
    TEST_ASSERT(otaDownloadIsComplete(1572864, 1572864));
    return true;
}

static bool test_incomplete_when_length_differs() {
    TEST_ASSERT(!otaDownloadIsComplete(0, 1000));
    TEST_ASSERT(!otaDownloadIsComplete(999, 1000));
    TEST_ASSERT(!otaDownloadIsComplete(1001, 1000));
    return true;
}

static bool test_undeclared_length_is_exempt() {
    TEST_ASSERT(otaDownloadIsComplete(0, -1));
    TEST_ASSERT(otaDownloadIsComplete(123456, -1));
    TEST_ASSERT(otaDownloadIsComplete(5, 0));
    return true;
}

static bool test_stall_boundary() {
    TEST_ASSERT_EQ(OTA_STALL_TIMEOUT_MS, 30000u);
    TEST_ASSERT(!otaDownloadStalled(0, 0));
    TEST_ASSERT(!otaDownloadStalled(0, 29999));
    TEST_ASSERT(otaDownloadStalled(0, 30000));
    TEST_ASSERT(otaDownloadStalled(0, 30001));
    TEST_ASSERT(!otaDownloadStalled(5000, 34999));
    TEST_ASSERT(otaDownloadStalled(5000, 35000));
    return true;
}

static bool test_stall_survives_millis_rollover() {
    const uint32_t last = 0xFFFFFF00u;
    TEST_ASSERT(!otaDownloadStalled(last, 0xFFFFFF10u));
    TEST_ASSERT(!otaDownloadStalled(last, 0x00000100u));
    TEST_ASSERT(!otaDownloadStalled(last, 0x0000742Fu));
    TEST_ASSERT(otaDownloadStalled(last, 0x00007430u));
    return true;
}

static bool test_stall_custom_timeout() {
    TEST_ASSERT(!otaDownloadStalled(100, 149, 50));
    TEST_ASSERT(otaDownloadStalled(100, 150, 50));
    return true;
}

// Same call shape as the firmware loop. The 10 s margin keeps real elapsed
// time on a slow machine from tripping the "not yet" assertion.
static bool test_stall_with_native_clock() {
    const uint32_t last = (uint32_t)millis();
    TEST_ASSERT(!otaDownloadStalled(last, (uint32_t)millis()));
    advance_milliseconds(20000);
    TEST_ASSERT(!otaDownloadStalled(last, (uint32_t)millis()));
    advance_milliseconds(10000);
    TEST_ASSERT(otaDownloadStalled(last, (uint32_t)millis()));
    return true;
}

static bool test_fault_text() {
    char out[64];
    otaDownloadFaultText(OtaDownloadFault::WRITE_FAILED, 1966080, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "Write failed at offset 1966080");
    otaDownloadFaultText(OtaDownloadFault::WRITE_FAILED, 0, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "Write failed at offset 0");
    otaDownloadFaultText(OtaDownloadFault::STALLED, 4096, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "Download stalled");
    otaDownloadFaultText(OtaDownloadFault::INCOMPLETE, 4096, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "Download incomplete");
    strcpy(out, "stale");
    otaDownloadFaultText(OtaDownloadFault::NONE, 4096, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "");
    return true;
}

static bool test_fault_text_fits_error_buffer() {
    char out[64];  // sizeof(WebServerManager::_otaError)
    otaDownloadFaultText(OtaDownloadFault::WRITE_FAILED, 4294967295u, out, sizeof(out));
    TEST_ASSERT_STR_EQ(out, "Write failed at offset 4294967295");
    char small[8];
    memset(small, 'x', sizeof(small));
    otaDownloadFaultText(OtaDownloadFault::INCOMPLETE, 0, small, sizeof(small));
    TEST_ASSERT_STR_EQ(small, "Downloa");
    return true;
}

// WebServerManager.cpp is too hardware-coupled for the native harness, so
// guard the loop's use of the helpers and its failure order in the source.
static bool test_run_ota_download_wiring() {
    std::string body = functionBody(readFile(g_sourcePath), "bool WebServerManager::runOtaDownload");
    TEST_ASSERT(!body.empty());
    TEST_ASSERT_EQ(countOf(body, "Update.write("), (size_t)1);
    TEST_ASSERT(body.find("otaWriteAccepted(Update.write(buf, bytesRead), bytesRead)") != std::string::npos);
    TEST_ASSERT(body.find("otaDownloadStalled(lastDataMs, millis())") != std::string::npos);
    TEST_ASSERT(appearInOrder(body, {"written += bytesRead;", "lastDataMs = millis();"}));
    TEST_ASSERT_EQ(countOf(body, "Update.abort();"), (size_t)1);
    TEST_ASSERT(appearInOrder(body, {
        "otaDownloadIsComplete(written, contentLength)",
        "Update.abort();",
        "http.end();",
        "resumeScanTask();",
        "otaDownloadFaultText(fault, written, self->_otaError, sizeof(self->_otaError));",
        "self->_otaState = OtaState::FAILED;",
        "showOTAError(self->_otaError);",
        "return false;",
        "Update.end(true)",
    }));
    return true;
}

// Spec failure exit order: serial log line, then printError only when the
// updater still has an error, then abort. Anchored at the completeness check
// so the earlier Update.begin failure exit cannot satisfy it.
static bool test_failure_exit_logs_and_prints_before_abort() {
    std::string body = functionBody(readFile(g_sourcePath), "bool WebServerManager::runOtaDownload");
    TEST_ASSERT(!body.empty());
    TEST_ASSERT(appearInOrder(body, {
        "otaDownloadIsComplete(written, contentLength)",
        "Serial.printf(\"OTA: Download aborted at %u of %d bytes\\n\"",
        "if (Update.hasError())",
        "Update.printError(Serial);",
        "Update.abort();",
    }));
    return true;
}

// The helper calls compile only through the include added by this change;
// the function-body wiring test cannot see it.
static bool test_guard_header_is_included() {
    std::string source = readFile(g_sourcePath);
    TEST_ASSERT(!source.empty());
    TEST_ASSERT(source.find("#include \"OtaChunkGuard.h\"") != std::string::npos);
    return true;
}

// test_fault_text_fits_error_buffer sizes its buffer from this contract;
// verify the declaration it claims.
static bool test_error_buffer_is_64_bytes() {
    std::string header = readFile(g_headerPath);
    TEST_ASSERT(!header.empty());
    TEST_ASSERT(header.find("char _otaError[64]") != std::string::npos);
    return true;
}

int main(int argc, char** argv) {
    if (argc > 1) g_sourcePath = argv[1];

    printf("OTA chunk guard tests\n");
    printf("=====================\n\n");

    RUN_TEST(test_write_accepted_requires_exact_count);
    RUN_TEST(test_write_accepted_zero_chunk);
    RUN_TEST(test_complete_when_length_matches);
    RUN_TEST(test_incomplete_when_length_differs);
    RUN_TEST(test_undeclared_length_is_exempt);
    RUN_TEST(test_stall_boundary);
    RUN_TEST(test_stall_survives_millis_rollover);
    RUN_TEST(test_stall_custom_timeout);
    RUN_TEST(test_stall_with_native_clock);
    RUN_TEST(test_fault_text);
    RUN_TEST(test_fault_text_fits_error_buffer);
    RUN_TEST(test_run_ota_download_wiring);
    RUN_TEST(test_failure_exit_logs_and_prints_before_abort);
    RUN_TEST(test_guard_header_is_included);
    RUN_TEST(test_error_buffer_is_64_bytes);

    print_test_summary();
    return _tests_failed > 0 ? 1 : 0;
}
