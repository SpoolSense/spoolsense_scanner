// Tray link store tests — #389. Saved links name the printer they are for.
#include "BambuLinkStore.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static BambuTrayLinks twoLinks() {
    BambuTrayLinks links;
    links.onScan("0A", 7, 0);
    links.onTrayFilled(BambuTray::fromMapping2(0, 0), 0);
    links.onScan("0B", 8, 0);
    links.onTrayFilled(BambuTray::fromMapping2(33, 3), 0);
    return links;
}

int main() {
    printf("=== Bambu tray link store tests ===\n");
    using BambuLinkStore::Loaded;
    const BambuTrayLinks links = twoLinks();
    uint8_t blob[BambuLinkStore::MAX_BLOB_SIZE];
    const size_t size = BambuLinkStore::save(links, "01P00C123456789", blob, sizeof(blob));
    CHECK(size == BambuLinkStore::HEADER_SIZE + 15 + links.blobSize() && blob[0] == BambuLinkStore::VERSION,
          "the serial goes in front of the links");

    BambuTrayLinks back;
    CHECK(BambuLinkStore::load(blob, size, "01P00C123456789", &back) == Loaded::Links && back.count() == 2 &&
              strcmp(back.spoolFor(BambuTray::fromMapping2(33, 3)).uid, "0B") == 0,
          "the same printer gets its links back");

    BambuTrayLinks other = twoLinks();
    CHECK(BambuLinkStore::load(blob, size, "01P00C987654321", &other) == Loaded::OtherPrinter && other.count() == 0,
          "another printer gets none");
    CHECK(BambuLinkStore::load(blob, size, "01P00C12345678", &other) == Loaded::OtherPrinter && other.count() == 0,
          "a serial that is a prefix is another printer");

    uint8_t old[BambuTrayLinks::MAX_BLOB_SIZE];
    const size_t oldSize = links.save(old, sizeof(old));
    BambuTrayLinks fromOld = twoLinks();
    CHECK(BambuLinkStore::load(old, oldSize, "01P00C123456789", &fromOld) == Loaded::NoPrinter && fromOld.count() == 0,
          "links saved without a printer are dropped");

    BambuTrayLinks cut = twoLinks();
    CHECK(BambuLinkStore::load(blob, size - 1, "01P00C123456789", &cut) == Loaded::Unreadable && cut.count() == 0,
          "a cut blob is unreadable and leaves no links");
    CHECK(BambuLinkStore::load(blob, 1, "01P00C123456789", &cut) == Loaded::Unreadable &&
              BambuLinkStore::load(nullptr, 0, "01P00C123456789", &cut) == Loaded::Unreadable,
          "so is a blob with only its first byte, or none");
    uint8_t badLength[sizeof(blob)];
    memcpy(badLength, blob, size);
    badLength[1] = 40;
    CHECK(BambuLinkStore::load(badLength, size, "01P00C123456789", &cut) == Loaded::Unreadable,
          "a serial length past SERIAL_MAX is unreadable");

    const BambuTrayLinks empty;
    const size_t emptySize = BambuLinkStore::save(empty, "S", blob, sizeof(blob));
    CHECK(emptySize == BambuLinkStore::HEADER_SIZE + 1 + empty.blobSize() &&
              BambuLinkStore::load(blob, emptySize, "S", &back) == Loaded::Links && back.count() == 0,
          "no links are saved for the printer too");
    CHECK(BambuLinkStore::save(links, "", blob, sizeof(blob)) == 0 &&
              BambuLinkStore::save(links, "12345678901234567890123456789012", blob, sizeof(blob)) == 0 &&
              BambuLinkStore::save(links, "S", blob, 10) == 0,
          "no serial, one too long, or too small a buffer: nothing written");

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
