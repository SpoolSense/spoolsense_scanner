// OTA trust tests (#367): the release-URL allow-list, how a failed download is
// reported, and the pinned root CA set.
#include "OtaUrlPolicy.h"
#include "OtaRootCerts.h"
#include <climits>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static int b64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Splits back-to-back PEM blocks into DER blobs; false on anything else.
static bool decodePem(const char* pem, std::vector<std::string>& ders) {
    static const char BEGIN[] = "-----BEGIN CERTIFICATE-----\n";
    static const char END[] = "-----END CERTIFICATE-----\n";
    const char* p = pem;
    while (*p) {
        if (strncmp(p, BEGIN, sizeof(BEGIN) - 1) != 0) return false;
        p += sizeof(BEGIN) - 1;
        const char* end = strstr(p, END);
        if (end == nullptr) return false;
        std::string der;
        unsigned acc = 0;
        int bits = 0;
        for (; p < end; ++p) {
            if (*p == '\n' || *p == '=') continue;
            const int v = b64Value(*p);
            if (v < 0) return false;
            acc = (acc << 6) | (unsigned)v;
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                der.push_back((char)((acc >> bits) & 0xFF));
            }
        }
        ders.push_back(der);
        p = end + sizeof(END) - 1;
    }
    return true;
}

// Total size a DER SEQUENCE with a two-byte length claims for itself; 0 if
// the blob does not start that way.
static size_t derDeclaredSize(const std::string& der) {
    if (der.size() < 4 || (unsigned char)der[0] != 0x30 || (unsigned char)der[1] != 0x82) return 0;
    return 4 + (((size_t)(unsigned char)der[2] << 8) | (size_t)(unsigned char)der[3]);
}

static std::string errorFor(int httpCode, int tlsErr, size_t size = 64) {
    char buf[64];
    memset(buf, 'x', sizeof(buf));
    otaFormatDownloadError(buf, size, httpCode, tlsErr);
    return std::string(buf);
}

static std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int main() {
    printf("=== OTA trust tests ===\n");

    CHECK(otaUrlAllowed("https://github.com/SpoolSense/spoolsense_scanner/releases/download/v1.11.4/firmware.bin"),
          "a SpoolSense release asset is allowed");
    CHECK(otaUrlAllowed("https://github.com/SpoolSense/"), "the bare prefix is allowed");
    CHECK(!otaUrlAllowed("https://github.com/SpoolSense"), "the prefix without its slash is rejected");
    CHECK(!otaUrlAllowed("https://github.com/SpoolSenseEvil/x.bin"), "a look-alike org is rejected");
    CHECK(!otaUrlAllowed("http://github.com/SpoolSense/x.bin"), "plain http is rejected");
    CHECK(!otaUrlAllowed("https://GitHub.com/SpoolSense/x.bin"), "host case must match");
    CHECK(!otaUrlAllowed("https://github.com/spoolsense/x.bin"), "org case must match");
    CHECK(!otaUrlAllowed("https://github.com.evil.example/SpoolSense/x.bin"), "a longer host is rejected");
    CHECK(!otaUrlAllowed("https://evil.example/https://github.com/SpoolSense/x.bin"),
          "the prefix inside another URL is rejected");
    CHECK(!otaUrlAllowed(" https://github.com/SpoolSense/x.bin"), "a leading space is rejected");
    CHECK(!otaUrlAllowed(""), "an empty URL is rejected");
    CHECK(!otaUrlAllowed(nullptr), "a null URL is rejected");

    CHECK(otaTlsErrorIsCertFailure(-0x2700), "X509 verify failed is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x7A00), "SSL bad certificate is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x7680), "SSL CA chain required is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x2180), "X509 invalid format is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x21E0), "X509 error with ASN.1 detail is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x2080), "the lowest X509 code is a certificate failure");
    CHECK(otaTlsErrorIsCertFailure(-0x3000), "the highest X509 code is a certificate failure");
    CHECK(!otaTlsErrorIsCertFailure(-0x2880), "X509 alloc failed is a memory problem");
    CHECK(!otaTlsErrorIsCertFailure(-0x2000), "a code just below the X509 range is not");
    CHECK(!otaTlsErrorIsCertFailure(-0x3080), "a code just above the X509 range is not");
    CHECK(!otaTlsErrorIsCertFailure(-0x7F00), "SSL alloc failed is a memory problem");
    CHECK(!otaTlsErrorIsCertFailure(-0x7780), "a fatal alert from the peer is not");
    CHECK(!otaTlsErrorIsCertFailure(-1), "a connect failure is not");
    CHECK(!otaTlsErrorIsCertFailure(0), "no TLS attempt is not");
    CHECK(!otaTlsErrorIsCertFailure(54), "a socket number is not");
    CHECK(!otaTlsErrorIsCertFailure(-0x8000), "a code outside the mbedTLS range is not");
    CHECK(!otaTlsErrorIsCertFailure(INT_MIN), "INT_MIN is not");

    CHECK(strcmp(OTA_TLS_FAIL_MSG, "Certificate check failed") == 0, "the certificate message text is fixed");
    CHECK(sizeof(OTA_TLS_FAIL_MSG) <= 64, "the certificate message fits the OTA error buffer");
    CHECK(errorFor(-1, -0x2700) == "Certificate check failed", "a rejected certificate is reported as such");
    CHECK(errorFor(-1, -1) == "Download failed: HTTP -1", "a connect failure keeps the generic text");
    CHECK(errorFor(-1, -0x7F00) == "Download failed: HTTP -1", "running out of memory keeps the generic text");
    CHECK(errorFor(-11, 54) == "Download failed: HTTP -11", "a read timeout keeps the generic text");
    CHECK(errorFor(404, 54) == "Download failed: HTTP 404", "an HTTP status keeps the generic text");
    CHECK(errorFor(404, -0x2700) == "Download failed: HTTP 404", "an HTTP status outranks a stale TLS error");
    CHECK(errorFor(-1, -0x2700, 8) == "Certifi", "the message is truncated and terminated in a short buffer");

    struct ExpectedRoot { const char* name; size_t derSize; };
    static const ExpectedRoot EXPECTED[] = {
        {"USERTrust ECC Certification Authority", 659},
        {"USERTrust RSA Certification Authority", 1506},
        {"Sectigo Public Server Authentication Root E46", 574},
        {"Sectigo Public Server Authentication Root R46", 1422},
        {"DigiCert Global Root G2", 914},
        {"ISRG Root X1", 1391},
        {"ISRG Root X2", 543},
    };
    const size_t expectedCount = sizeof(EXPECTED) / sizeof(EXPECTED[0]);

    CHECK(strlen(OTA_ROOT_CA_PEM) + 1 == sizeof(OTA_ROOT_CA_PEM), "the pinned PEM has no embedded NUL");
    CHECK(strlen(OTA_ROOT_CA_PEM) == 9879, "the pinned PEM text is 9879 chars");
    std::vector<std::string> ders;
    CHECK(decodePem(OTA_ROOT_CA_PEM, ders), "the pinned roots are back-to-back PEM blocks");
    CHECK(ders.size() == expectedCount, "exactly seven roots are pinned");
    for (size_t i = 0; i < ders.size() && i < expectedCount; i++) {
        const std::string name = EXPECTED[i].name;
        CHECK(ders[i].size() == EXPECTED[i].derSize, (name + ": DER size").c_str());
        CHECK(derDeclaredSize(ders[i]) == ders[i].size(), (name + ": DER length field matches").c_str());
        CHECK(ders[i].find(name) != std::string::npos, (name + ": subject name present").c_str());
    }

    const std::string src = readFile("../../src/WebServerManager.cpp");
    CHECK(!src.empty(), "WebServerManager.cpp is readable from test/native");
    CHECK(src.find("setInsecure") == std::string::npos, "the firmware download never turns certificate checks off");
    CHECK(src.find("secureClient.setCACert(OTA_ROOT_CA_PEM);") != std::string::npos,
          "the firmware download trusts only the pinned roots");
    CHECK(src.find("if (!otaUrlAllowed(url))") != std::string::npos, "the update handler uses the shared URL check");

    if (failures == 0) printf("All OTA trust tests passed\n");
    else printf("%d test(s) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
