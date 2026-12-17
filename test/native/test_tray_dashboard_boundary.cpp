// Tray dashboard boundary and cross-stage tests — issue #260: payload field
// limits, tray index edges, ticket wrap pairs, and queued update/assign/deduct
// sequences applied by the main loop in arrival order.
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

// Single tray at the last in-range index (MAX_TRAYS - 1).
static TrayDashboardState makeDashEdge() {
    TrayDashboardState d = {};
    d.has_data = true;
    d.tray_count = 1;
    d.trays[0].tray_index = MAX_TRAYS - 1;
    d.trays[0].weight_g = 250;
    d.trays[0].populated = true;
    d.trays[0].uid[0] = '\0';
    d.trays[0].spoolman_id = -1;
    return d;
}

int main() {
    printf("=== Tray dashboard boundary/cross-stage tests (#260) ===\n");

    // ── makeAssign field limits ──
    {
        TrayAssignPayload p = TrayOps::makeAssign(1, "0123456789ABCDEF", 42);
        CHECK(strcmp(p.uid, "0123456789ABCDEF") == 0 && p.uid[16] == '\0',
              "b1: makeAssign keeps a uid of exactly 16 chars with terminator");
    }
    {
        TrayAssignPayload p = TrayOps::makeAssign(1, "0123456789ABCDE", 42);
        CHECK(strcmp(p.uid, "0123456789ABCDE") == 0 && p.uid[16] == '\0',
              "b2: makeAssign keeps a 15-char uid unchanged");
    }

    // ── index MAX_TRAYS-1 edge ──
    {
        TrayDashboardState dash = makeDashEdge();
        TrayAssignPayload p = TrayOps::makeAssign(MAX_TRAYS - 1, UID_A, 42);
        CHECK(TrayOps::applyAssign(dash, p) == TrayOps::AssignResult::Assigned
                  && strcmp(dash.trays[0].uid, UID_A) == 0 && dash.trays[0].spoolman_id == 42,
              "b3: applyAssign accepts index MAX_TRAYS-1 when present");
    }
    {
        TrayDashboardState dash = makeDashEdge();
        TrayDashboardState before = dash;
        CHECK(TrayOps::applyAssign(dash, TrayOps::makeAssign(MAX_TRAYS - 2, UID_A, 1))
                      == TrayOps::AssignResult::TrayNotFound
                  && memcmp(&dash, &before, sizeof(dash)) == 0,
              "b4: applyAssign reports TrayNotFound for absent index just below edge");
    }
    {
        TrayDashboardState dash = makeDashEdge();
        TrayDeductPayload p = {}; p.tray_index = MAX_TRAYS - 1; p.grams = 100.0f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[0].weight_g == 150,
              "b5: applyDeduct finds the tray at index MAX_TRAYS-1");
    }
    {
        TrayDashboardState dash = makeDashEdge();
        TrayOps::applyAssign(dash, TrayOps::makeAssign(MAX_TRAYS - 1, UID_A, 42));
        char buf[17] = {0};
        CHECK(TrayOps::findUid(dash, MAX_TRAYS - 1, buf, sizeof(buf)) && strcmp(buf, UID_A) == 0,
              "b6: findUid finds the tray at index MAX_TRAYS-1");
    }

    // ── empty dashboard ──
    {
        TrayDashboardState dash = {};
        TrayDashboardState before = dash;
        CHECK(TrayOps::applyAssign(dash, TrayOps::makeAssign(0, UID_A, 1))
                      == TrayOps::AssignResult::TrayNotFound
                  && memcmp(&dash, &before, sizeof(dash)) == 0,
              "b7: applyAssign on empty dashboard reports TrayNotFound, state untouched");
    }

    // ── deduct value edges ──
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p = {}; p.tray_index = 0; p.grams = 65535.0f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[0].weight_g == 0,
              "b8: deduct of exactly 65535.0g takes the clamp path, floors at 0");
    }
    {
        TrayDashboardState dash = makeDash();
        TrayDeductPayload p = {}; p.tray_index = 1; p.grams = 249.9f;
        CHECK(TrayOps::applyDeduct(dash, p) && dash.trays[1].weight_g == 1,
              "b9: deduct 249.9g from 250g truncates to 249, leaving 1g");
    }

    // ── SnapshotSlot reuse and wrap pair ──
    {
        TrayOps::SnapshotSlot slot;
        TrayDashboardState A = makeDash(); A.trays[0].weight_g = 5;
        TrayDashboardState B = makeDash(); B.trays[1].weight_g = 6;
        TrayDashboardState live = {};
        uint32_t t1 = slot.stage(A);
        slot.take(t1, live);
        uint32_t t2 = slot.stage(B);
        CHECK(t2 == t1 + 1 && slot.take(t2, live) && memcmp(&live, &B, sizeof(B)) == 0,
              "b10: slot accepts a new stage after a successful take and it applies");
    }
    {
        TrayOps::SnapshotSlot slot;
        slot.lastTicket = 0xFFFFFFFEu;
        TrayDashboardState A = makeDash();
        uint32_t t1 = slot.stage(A);
        uint32_t t2 = slot.stage(A);
        CHECK(t1 == 0xFFFFFFFFu && t2 == 1,
              "b11: tickets go 0xFFFFFFFF then wrap to 1, never 0");
    }

    // ── cross-stage: shared payload reused after sends ──
    {
        MessageCapture::reset();
        TrayAssignPayload shared = TrayOps::makeAssign(0, UID_A, 11);
        AppMessage msgA = {};
        msgA.type = AppMessageType::TRAY_ASSIGN;
        msgA.payload.trayAssign = shared;
        FakeApplicationManager::getInstance().sendMessage(msgA, 50);
        shared = TrayOps::makeAssign(3, UID_B, 22);
        AppMessage msgB = {};
        msgB.type = AppMessageType::TRAY_ASSIGN;
        msgB.payload.trayAssign = shared;
        FakeApplicationManager::getInstance().sendMessage(msgB, 50);
        shared.tray_index = 1;
        shared.uid[0] = '\0';
        shared.spoolman_id = 0;

        TrayDashboardState dash = makeDash();
        for (const AppMessage& m : MessageCapture::messages) {
            if (m.type == AppMessageType::TRAY_ASSIGN) TrayOps::applyAssign(dash, m.payload.trayAssign);
        }
        CHECK(strcmp(dash.trays[0].uid, UID_A) == 0 && dash.trays[0].spoolman_id == 11
                  && strcmp(dash.trays[2].uid, UID_B) == 0 && dash.trays[2].spoolman_id == 22
                  && dash.trays[1].uid[0] == '\0',
              "x1: mutating a shared payload after sending leaves captured messages intact");
    }

    // ── cross-stage: two queued updates, newest wins ──
    {
        MessageCapture::reset();
        TrayOps::SnapshotSlot slot;
        TrayDashboardState A = makeDash(); A.trays[0].weight_g = 5;
        TrayDashboardState B = makeDash(); B.trays[1].weight_g = 6;
        uint32_t t1 = slot.stage(A);
        AppMessage m1 = {};
        m1.type = AppMessageType::TRAY_UPDATE;
        m1.payload.trayUpdate.ticket = t1;
        FakeApplicationManager::getInstance().sendMessage(m1, 50);
        uint32_t t2 = slot.stage(B);
        AppMessage m2 = {};
        m2.type = AppMessageType::TRAY_UPDATE;
        m2.payload.trayUpdate.ticket = t2;
        FakeApplicationManager::getInstance().sendMessage(m2, 50);

        CHECK(MessageCapture::countOf(AppMessageType::TRAY_UPDATE) == 2
                  && MessageCapture::messages[0].payload.trayUpdate.ticket == t1
                  && MessageCapture::messages[1].payload.trayUpdate.ticket == t2,
              "x2a: both update messages queued with their own tickets");
        TrayDashboardState live = {};
        bool r1 = slot.take(MessageCapture::messages[0].payload.trayUpdate.ticket, live);
        bool r2 = slot.take(MessageCapture::messages[1].payload.trayUpdate.ticket, live);
        CHECK(!r1 && r2 && memcmp(&live, &B, sizeof(B)) == 0,
              "x2b: applying the queue in order skips the overtaken update, newest applies");
    }

    // ── cross-stage: update then deduct in queue order ──
    {
        MessageCapture::reset();
        TrayOps::SnapshotSlot slot;
        TrayDashboardState S = makeDash(); S.trays[1].weight_g = 500;
        uint32_t t = slot.stage(S);
        AppMessage m1 = {};
        m1.type = AppMessageType::TRAY_UPDATE;
        m1.payload.trayUpdate.ticket = t;
        FakeApplicationManager::getInstance().sendMessage(m1, 50);
        AppMessage m2 = {};
        m2.type = AppMessageType::TRAY_DEDUCT;
        m2.payload.trayDeduct.tray_index = 1;
        m2.payload.trayDeduct.grams = 100.0f;
        FakeApplicationManager::getInstance().sendMessage(m2, 50);

        TrayDashboardState live = {};
        bool allOk = true;
        for (const AppMessage& m : MessageCapture::messages) {
            if (m.type == AppMessageType::TRAY_UPDATE) allOk = allOk && slot.take(m.payload.trayUpdate.ticket, live);
            else if (m.type == AppMessageType::TRAY_DEDUCT) allOk = allOk && TrayOps::applyDeduct(live, m.payload.trayDeduct);
        }
        CHECK(allOk && live.trays[1].weight_g == 400 && live.trays[0].weight_g == 1000,
              "x3: deduct after an update subtracts from the applied snapshot");
        MessageCapture::reset();
    }

    printf(failures ? "FAILED: %d checks failed\n" : "All checks passed\n", failures);
    return failures ? 1 : 0;
}
