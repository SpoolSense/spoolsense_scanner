// OTA download flow tests (#367): cross-stage checks that the update handler
// and the download task wire the shared policy pieces together in the order
// the spec pins, plus policy boundaries the base suite does not pin.
#include "OtaUrlPolicy.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

static std::string errorFor(int httpCode, int tlsErr, size_t size) {
    char buf[64];
    memset(buf, 'x', sizeof(buf));
    otaFormatDownloadError(buf, size, httpCode, tlsErr);
    return std::string(buf);
}

int main() {
    printf("=== OTA download flow tests ===\n");

    // Policy boundaries not pinned by the base suite.
    CHECK(strlen(OTA_TLS_FAIL_MSG) == 24, "the certificate message is 24 chars");
    CHECK(otaDownloadFailedCertCheck(-1, -0x2700), "a negative code with a cert error is a cert failure");
    CHECK(!otaDownloadFailedCertCheck(0, -0x2700), "httpCode 0 is not negative so the TLS error is ignored");
    CHECK(!otaDownloadFailedCertCheck(-1, -1), "a negative code with a connect error is not a cert failure");
    CHECK(!otaTlsErrorIsCertFailure(-0x7FFF), "the lowest accepted mbedTLS magnitude is not a cert failure");
    CHECK(errorFor(-1, -0x2700, 25) == "Certificate check failed", "25 bytes hold the full cert message");
    CHECK(errorFor(-1, -0x2700, 24) == "Certificate check faile", "24 bytes truncate one char short");

    const std::string src = readFile("../../src/WebServerManager.cpp");
    CHECK(!src.empty(), "WebServerManager.cpp is readable from test/native");
    if (src.empty()) {
        printf("%d test(s) FAILED\n", failures);
        return 1;
    }

    CHECK(src.find("#include \"OtaUrlPolicy.h\"") != std::string::npos, "the URL policy header is included");
    CHECK(src.find("#include \"OtaRootCerts.h\"") != std::string::npos, "the root CA header is included");

    // handleApiUpdateFromUrl keeps its guards in order: empty check, then the
    // shared prefix check, then the unchanged 403 body.
    const size_t emptyPos = src.find("if (strlen(url) == 0)");
    const size_t allowPos = src.find("if (!otaUrlAllowed(url))");
    const size_t denyPos = src.find("sendError(403, \"OTA URL must be a SpoolSense GitHub release\")");
    CHECK(emptyPos != std::string::npos && allowPos != std::string::npos && emptyPos < allowPos,
          "the empty-URL check runs before the shared prefix check");
    CHECK(allowPos != std::string::npos && denyPos != std::string::npos && allowPos < denyPos,
          "the 403 body stays attached to the rejected prefix");

    // runOtaDownload setup: pinned roots are installed before the request
    // begins, and strict redirects keep the redirect target verified.
    const size_t caPos = src.find("secureClient.setCACert(OTA_ROOT_CA_PEM);");
    const size_t redirectPos = src.find("http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);");
    const size_t beginPos = src.find("http.begin(secureClient, self->_otaUrl);");
    CHECK(caPos != std::string::npos && redirectPos != std::string::npos && caPos < redirectPos &&
          redirectPos < beginPos, "the roots and strict redirects are set before begin");

    // Failure block: everything from GET to return false, in the pinned order.
    const size_t getPos = src.find("int httpCode = http.GET();");
    const size_t blockEnd = getPos == std::string::npos ? std::string::npos
                                                         : src.find("return false;", getPos);
    CHECK(getPos != std::string::npos && blockEnd != std::string::npos, "the download failure block is found");
    if (getPos != std::string::npos && blockEnd != std::string::npos) {
        const std::string block = src.substr(getPos, blockEnd - getPos);
        const size_t heapPos = block.find("OTA: Lowest free heap since boot: %u");
        const size_t givePos = block.find("xSemaphoreGive(g_httpMutex)");
        const size_t detailPos = block.find("char tlsDetail[96] = {0};");
        const size_t lastErrPos = block.find("secureClient.lastError(tlsDetail, sizeof(tlsDetail));");
        const size_t certBranchPos = block.find("if (otaDownloadFailedCertCheck(httpCode, tlsErr))");
        const size_t certLogPos = block.find("OTA: Certificate check failed (TLS %d: %s)");
        const size_t genericLogPos = block.find("OTA: Download failed, HTTP %d");
        const size_t tlsLogPos = block.find("OTA: TLS error %d: %s");
        const size_t endPos = block.find("http.end();");
        const size_t resumePos = block.find("NFCManager::getInstance().resumeScanTask();");
        const size_t fmtPos = block.find("otaFormatDownloadError(self->_otaError, sizeof(self->_otaError), httpCode, tlsErr);");
        const size_t failedPos = block.find("self->_otaState = OtaState::FAILED;");
        const size_t dispPos = block.find("self->_display->showOTAError(self->_otaError);");
        CHECK(heapPos != std::string::npos && heapPos < givePos, "the lowest free heap is logged right after GET");
        CHECK(givePos != std::string::npos && detailPos != std::string::npos && lastErrPos != std::string::npos &&
              givePos < detailPos && detailPos < lastErrPos, "the mutex is given before the TLS error is read");
        CHECK(certBranchPos != std::string::npos && certLogPos != std::string::npos &&
              genericLogPos != std::string::npos && tlsLogPos != std::string::npos &&
              certBranchPos < certLogPos && certLogPos < genericLogPos && genericLogPos < tlsLogPos,
              "the log branches follow the cert check with the TLS detail only on the generic path");
        CHECK(lastErrPos != std::string::npos && endPos != std::string::npos && resumePos != std::string::npos &&
              fmtPos != std::string::npos && failedPos != std::string::npos && dispPos != std::string::npos &&
              endPos < resumePos && resumePos < fmtPos && fmtPos < failedPos && failedPos < dispPos,
              "the exit order stays give, end, resume, error text, FAILED, display");
    }

    // The drain-and-hold refusal path is unchanged and sits before the TLS setup.
    const size_t busyPos = src.find("\"Device busy — try again\"");
    CHECK(busyPos != std::string::npos && caPos != std::string::npos && busyPos < caPos,
          "the drain-and-hold refusal still precedes the TLS setup");

    // The error buffer the cert message must fit into is still 64 bytes.
    const std::string hdr = readFile("../../src/WebServerManager.h");
    CHECK(hdr.find("char _otaError[64]") != std::string::npos, "the OTA error buffer is still 64 bytes");
    CHECK(strlen(OTA_TLS_FAIL_MSG) + 1 <= 64, "the cert message fits the error buffer");

    if (failures == 0) printf("All OTA download flow tests passed\n");
    else printf("%d test(s) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
