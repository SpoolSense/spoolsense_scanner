// Tray dashboard tests — issue #260: tray assign/deduct/update travel inside
// the queued AppMessage, the main loop is the only writer, and a full update
// applies in arrival order via the ticketed snapshot slot.
#include "TrayDashboardOps.h"
#include "MessageCapture.h"
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL %s\n", msg); failures++; } \
                              else { printf("  PASS %s\n", msg); } } while (0)

static const char* UID_A = "04A651B2C3D480";
static const char* UID_B = "04E9A7AD8F6180";

static TrayDashboardState makeDash() {
    TrayDashboardState d = {};
    d.has_data = true;
    d.tray_count = 3;
    d.trays[0].tray_index = 0; d.trays[0].weight_g = 1000; d.trays[0].populated = true;
    d.trays[0].uid[0] = '\0';   d.trays[0].spoolman_id = -1;
    d.trays[1].tray_index = 1; d.trays[1].weight_g = 250; d.trays[1].populated = true;
    d.trays[1].uid[0] = '\0';   d.trays[1].spoolman_id = -1;
    d.trays[2].tray_index = 3; d.trays[2].weight_g = 40; d.trays[2].populated = true;
    d.trays[2].uid[0] = '\0';   d.trays[2].spoolman_id = -1;
    return d;
}

int main() {
    printf("=== Tray dashboard tests (#260) ===\n");

    // ── makeAssign ──
    {
        TrayAssignPayload p = TrayOps::makeAssign(1, UID_A, 42);
        CHECK(p.tray_index == 1 && strcmp(p.uid, UID_A) == 0 && p.spoolman_id == 42,
              "1: makeAssign copies index, uid, spoolman_id");
    }
    {
        TrayAssignPayload p = TrayOps::makeAssign(1, "0123456789ABCDEFXYZ", 7);
        CHECK(strcmp(p.uid, "0123456789ABCDEF") == 0 && p.uid[16] == '\0',
              "2: makeAssign truncates overlong uid to 16 chars with terminator");
    }
    {
        TrayAssignPayload p = TrayOps::makeAssign(2, nullptr, -1);
        CHECK(p.tray_index == 2 && p.uid[0] == '\0' && p.spoolman_id == -1,
              "3: makeAssign with null uid yields empty string");
    }

    // ── applyAssign ──
    {
        TrayDashboardState dash = makeDash();
        TrayDashboardState before = dash;
        TrayAssignPayload p = TrayOps::makeAssign(1, UID_A, 42);
        bool ok = TrayOps::applyAssign(dash, p) == TrayOps::AssignResult::Assigned;
        CHECK(ok && strcmp(dash.trays[1].uid, UID_A) == 0 && dash.trays[1].spoolman_id == 42
                  && memcmp(&dash.trays[0], &before.trays[0], sizeof(TrayData)) == 0
                  && memcmp(&dash.trays[2], &before.trays[2], sizeof(TrayData)) == 0,
              "4: applyAssign updates only the matching tray");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDashboardState before = dash;
        bool r = TrayOps::applyAssign(dash, TrayOps::makeAssign(16, UID_A, 1)) == TrayOps::AssignResult::IndexOutOfRange;
        CHECK(r && memcmp(&dash, &before, sizeof(dash)) == 0,
              "5: applyAssign rejects index 16 as out of range, state untouched");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDashboardState before = dash;
        bool r = TrayOps::applyAssign(dash, TrayOps::makeAssign(2, UID_A, 1)) == TrayOps::AssignResult::TrayNotFound;
        CHECK(r && memcmp(&dash, &before, sizeof(dash)) == 0,
              "6: applyAssign reports TrayNotFound for absent index 2");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayOps::applyAssign(dash, TrayOps::makeAssign(1, UID_A, 42));
        bool r = TrayOps::applyAssign(dash, TrayOps::makeAssign(1, "", -1)) == TrayOps::AssignResult::Assigned;
        CHECK(r && dash.trays[1].uid[0] == '\0' && dash.trays[1].spoolman_id == -1,
              "7: re-assign with empty uid clears UID and spoolman_id");
    }

    // ── #260 regression: two assigns in a burst keep their own payloads ──
    {
        MessageCapture::reset();
        AppMessage msgA = {};
        msgA.type = AppMessageType::TRAY_ASSIGN;
        msgA.payload.trayAssign = TrayOps::makeAssign(0, UID_A, 11);
        FakeApplicationManager::getInstance().sendMessage(msgA, 50);
        AppMessage msgB = {};
        msgB.type = AppMessageType::TRAY_ASSIGN;
        msgB.payload.trayAssign = TrayOps::makeAssign(3, UID_B, 22);
        FakeApplicationManager::getInstance().sendMessage(msgB, 50);

        CHECK(MessageCapture::countOf(AppMessageType::TRAY_ASSIGN) == 2,
              "8a: both assigns captured in queue order");
        CHECK(strcmp(MessageCapture::messages[0].payload.trayAssign.uid, UID_A) == 0,
              "8b: first message still carries UID_A after second was sent");

        TrayDashboardState dash = makeDash();
        for (const AppMessage& m : MessageCapture::messages) {
            if (m.type == AppMessageType::TRAY_ASSIGN) TrayOps::applyAssign(dash, m.payload.trayAssign);
        }
        CHECK(strcmp(dash.trays[0].uid, UID_A) == 0 && dash.trays[0].spoolman_id == 11
                  && strcmp(dash.trays[2].uid, UID_B) == 0 && dash.trays[2].spoolman_id == 22
                  && dash.trays[1].uid[0] == '\0',
              "8c: applying both in order assigns tray 0 and tray 3, tray 1 untouched");
        MessageCapture::reset();
    }

    // ── applyDeduct ──
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p = {}; p.tray_index = 1; p.grams = 100.9f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[1].weight_g == 150,
              "9: deduct truncates to whole grams (250 - 100 = 150)");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p = {}; p.tray_index = 3; p.grams = 500.0f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[2].weight_g == 0,
              "10: deduct larger than weight floors at 0");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDashboardState before = dash;
        TrayDeductPayload p = {}; p.tray_index = 2; p.grams = 10.0f;
        CHECK(!TrayOps::applyDeduct(dash, p) && memcmp(&dash, &before, sizeof(dash)) == 0,
              "11: deduct for absent tray returns false, state untouched");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p = {}; p.tray_index = 0; p.grams = 70000.0f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[0].weight_g == 0,
              "12: deduct above uint16 range clamps to 65535, floors at 0");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p0 = {}; p0.tray_index = 0; p0.grams = 0.0f;
        TrayDeductPayload pN = {}; pN.tray_index = 0; pN.grams = -5.0f;
        CHECK(TrayOps::applyDeduct(dash, p0) && TrayOps::applyDeduct(dash, pN)
                  && dash.trays[0].weight_g == 1000,
              "13: zero and negative grams deduct nothing");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p1 = {}; p1.tray_index = 0; p1.grams = 100.0f;
        TrayDeductPayload p2 = {}; p2.tray_index = 0; p2.grams = 200.0f;
        TrayOps::applyDeduct(dash, p1);
        TrayOps::applyDeduct(dash, p2);
        CHECK(dash.trays[0].weight_g == 700, "14: two deducts in a burst both count");
    }

    // ── findUid ──
    {
        TrayDashboardState dash = makeDash();
        TrayOps::applyAssign(dash, TrayOps::makeAssign(1, UID_A, 42));
        char buf[17] = {0};
        bool ok = TrayOps::findUid(dash, 1, buf, sizeof(buf));
        dash = TrayDashboardState{};
        CHECK(ok && strcmp(buf, UID_A) == 0 && strcmp(buf, UID_A) == 0,
              "15: findUid copies a private snapshot that survives clearing the source");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayOps::applyAssign(dash, TrayOps::makeAssign(1, UID_A, 42));
        char buf[17] = {0};
        CHECK(!TrayOps::findUid(dash, 0, buf, sizeof(buf))   // tray present, no UID
                  && !TrayOps::findUid(dash, 9, buf, sizeof(buf))  // tray absent
                  && !TrayOps::findUid(dash, 1, buf, 0)            // zero-length buffer
                  && !TrayOps::findUid(dash, 1, nullptr, sizeof(buf)),
              "16: findUid false for no-UID, absent tray, zero len, null out");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayOps::applyAssign(dash, TrayOps::makeAssign(1, UID_A, 42));
        char small5[5] = {0};
        CHECK(TrayOps::findUid(dash, 1, small5, sizeof(small5)) && strcmp(small5, "04A6") == 0,
              "17: findUid truncates to the caller's buffer");
    }

    // ── SnapshotSlot ──
    {
        TrayOps::SnapshotSlot slot;
        TrayDashboardState live = makeDash();
        TrayDashboardState before = live;
        CHECK(!slot.take(0, live) && !slot.take(1, live) && memcmp(&live, &before, sizeof(live)) == 0,
              "18: empty slot takes fail for ticket 0 and 1, live unchanged");
    }
    {
        TrayOps::SnapshotSlot slot;
        TrayDashboardState A = makeDash();
        TrayDashboardState live = {};
        uint32_t t1 = slot.stage(A);
        bool first = slot.take(t1, live);
        bool second = slot.take(t1, live);
        CHECK(t1 == 1 && first && memcmp(&live, &A, sizeof(A)) == 0 && !second,
              "19: staged snapshot applies once, second take of same ticket fails");
    }
    {
        TrayOps::SnapshotSlot slot;
        TrayDashboardState live = makeDash();
        TrayDashboardState A = makeDash(); A.trays[0].weight_g = 5;
        TrayDashboardState B = makeDash(); B.trays[1].weight_g = 6;
        uint32_t t1 = slot.stage(A);
        TrayAssignPayload X = TrayOps::makeAssign(1, UID_A, 42);
        uint32_t t2 = slot.stage(B);
        bool take1 = slot.take(t1, live);
        bool assign = TrayOps::applyAssign(live, X) == TrayOps::AssignResult::Assigned;
        bool take2 = slot.take(t2, live);
        CHECK(t2 == t1 + 1 && !take1 && assign && take2 && memcmp(&live, &B, sizeof(B)) == 0
                  && live.trays[1].uid[0] == '\0',
              "20: overtaken ticket skipped, assign lost, newest snapshot wins");
    }
    {
        TrayOps::SnapshotSlot slot;
        slot.lastTicket = 0xFFFFFFFFu;
        TrayDashboardState A = makeDash();
        CHECK(slot.stage(A) == 1, "21: ticket wraps 0xFFFFFFFF to 1, never 0");
    }

    // ── Layout ──
    CHECK(sizeof(TrayDashboardState) == 644 && sizeof(TrayAssignPayload) == 24,
          "22: TrayDashboardState 644 B, TrayAssignPayload 24 B");

    printf(failures ? "FAILED: %d checks failed\n" : "All checks passed\n", failures);
    return failures ? 1 : 0;
}
