#include <QtTest/QtTest>
#include "../src/permissionmanager.h"
#include <QSignalSpy>

class TestPermissionManager : public QObject
{
    Q_OBJECT

private slots:
    void testDefaultPolicyIsConfirm()
    {
        PermissionManager pm;
        QCOMPARE(pm.getDefaultPolicy(), PermissionPolicy::Confirm);
    }

    void testSetDefaultPolicyAllow()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        QCOMPARE(pm.getDefaultPolicy(), PermissionPolicy::Allow);
    }

    void testSetDefaultPolicyDeny()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Deny);
        QCOMPARE(pm.getDefaultPolicy(), PermissionPolicy::Deny);
    }

    void testSetDefaultPolicyConfirm()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        pm.setDefaultPolicy(PermissionPolicy::Confirm);
        QCOMPARE(pm.getDefaultPolicy(), PermissionPolicy::Confirm);
    }

    void testToolPolicyOverridesDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Deny);
        pm.setToolPolicy("terminal", PermissionPolicy::Allow);

        QCOMPARE(pm.getToolPolicy("terminal"), PermissionPolicy::Allow);
        QCOMPARE(pm.getToolPolicy("other_tool"), PermissionPolicy::Deny);
    }

    void testGetToolPolicyUnsetTool()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        QCOMPARE(pm.getToolPolicy("unset_tool"), PermissionPolicy::Allow);
    }

    void testRequestPermissionAllowSkipsDialog()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        QSignalSpy spy(&pm, &PermissionManager::permissionRequested);

        QVERIFY(pm.requestPermission("any_tool"));
        QCOMPARE(spy.count(), 0);   // an explicit Allow never bothers the user
    }

    void testRequestPermissionDenyWithoutAsking()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Deny);
        QSignalSpy spy(&pm, &PermissionManager::permissionRequested);

        QVERIFY(!pm.requestPermission("any_tool"));
        QCOMPARE(spy.count(), 0);
    }

    void testRequestPermissionFailsClosedWithoutUi()
    {
        // Confirm policy, but nothing can answer: deny rather than hang.
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Confirm);
        QVERIFY(!pm.requestPermission("any_tool"));
    }

    void testToolSpecificConfirmOverridesAllowDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        pm.setToolPolicy("dangerous_tool", PermissionPolicy::Confirm);

        // With no UI the Confirm override fails closed. Had the Allow default
        // been used instead, this would have returned true without asking.
        QVERIFY(!pm.requestPermission("dangerous_tool"));
        QVERIFY(pm.requestPermission("harmless_tool"));
    }

    void testGrantIsHonouredByPendingRequest()
    {
        PermissionManager pm;
        pm.setPermissionUiActive(true);

        QString seenTool;
        QObject::connect(&pm, &PermissionManager::permissionRequested, &pm,
                         [&pm, &seenTool](const QString &tool, const QJsonObject &) {
                             seenTool = tool;
                             pm.grantPermission(tool);
                         });

        QVERIFY(pm.requestPermission("tool_a"));
        QCOMPARE(seenTool, QStringLiteral("tool_a"));
    }

    void testDenyIsHonouredByPendingRequest()
    {
        PermissionManager pm;
        pm.setPermissionUiActive(true);

        QObject::connect(&pm, &PermissionManager::permissionRequested, &pm,
                         [&pm](const QString &tool, const QJsonObject &) {
                             pm.denyPermission(tool);
                         });

        QVERIFY(!pm.requestPermission("tool_a"));
    }

    void testCancelPendingRequestDenies()
    {
        // Models a dialog dismissed with ESC / the window close button.
        PermissionManager pm;
        pm.setPermissionUiActive(true);

        QObject::connect(&pm, &PermissionManager::permissionRequested, &pm,
                         [&pm](const QString &, const QJsonObject &) {
                             pm.cancelPendingRequest();
                         });

        QVERIFY(!pm.requestPermission("tool_a"));
    }

    void testArgsAreForwardedToTheDialog()
    {
        PermissionManager pm;
        pm.setPermissionUiActive(true);

        QString seenCommand;
        QObject::connect(&pm, &PermissionManager::permissionRequested, &pm,
                         [&pm, &seenCommand](const QString &tool, const QJsonObject &args) {
                             seenCommand = args.value("command").toString();
                             pm.denyPermission(tool);
                         });

        QVERIFY(!pm.requestPermission("terminal",
                                      QJsonObject{{"command", "rm -rf build"}}));
        QCOMPARE(seenCommand, QStringLiteral("rm -rf build"));
    }

    void testClearSessionPermissions()
    {
        PermissionManager pm;
        pm.grantPermission("tool_a");
        pm.grantPermission("tool_b");

        pm.clearSessionPermissions();

        // No UI is attached, so the Confirm default must now fail closed:
        // proves the cleared grants are not consulted any more.
        QVERIFY(!pm.requestPermission("tool_a"));
        QVERIFY(!pm.requestPermission("tool_b"));
    }

    void testRequestPermissionEmitsSignal()
    {
        PermissionManager pm;
        pm.setPermissionUiActive(true);   // otherwise it fails closed, no signal

        QSignalSpy spy(&pm, &PermissionManager::permissionRequested);

        // Act as the UI: answer from inside the signal so the wait loop exits.
        QString requestedTool;
        QObject::connect(&pm, &PermissionManager::permissionRequested,
                         &pm, [&pm, &requestedTool](const QString &tool, const QJsonObject &) {
                             requestedTool = tool;
                             pm.grantPermission(tool);
                         });

        QVERIFY(pm.requestPermission("tool_a"));

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("tool_a"));
        QCOMPARE(requestedTool, QStringLiteral("tool_a"));
    }


    void testGrantEmitsSignal()
    {
        PermissionManager pm;
        QSignalSpy spy(&pm, &PermissionManager::permissionGranted);

        pm.grantPermission("tool_a");
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("tool_a"));
    }

    void testDenyEmitsSignal()
    {
        PermissionManager pm;
        QSignalSpy spy(&pm, &PermissionManager::permissionDenied);

        pm.denyPermission("tool_a");
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("tool_a"));
    }

    void testRequestPermissionAllowDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        QVERIFY(pm.requestPermission("tool_a"));
    }

    void testRequestPermissionDenyDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Deny);
        QVERIFY(!pm.requestPermission("tool_a"));
    }

    void testRequestPermissionConfirmDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Confirm);
        QVERIFY(!pm.requestPermission("tool_a"));
    }

    void testPolicyChangeAfterGrant()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        pm.grantPermission("tool_a");

        // Policy decides first: an explicit Allow still runs unattended.
        QVERIFY(pm.requestPermission("tool_a"));

        pm.setDefaultPolicy(PermissionPolicy::Deny);
        QVERIFY(!pm.requestPermission("tool_a"));
    }

    void testToolPolicyOverwritten()
    {
        PermissionManager pm;
        pm.setToolPolicy("tool_a", PermissionPolicy::Allow);
        QCOMPARE(pm.getToolPolicy("tool_a"), PermissionPolicy::Allow);

        pm.setToolPolicy("tool_a", PermissionPolicy::Deny);
        QCOMPARE(pm.getToolPolicy("tool_a"), PermissionPolicy::Deny);
    }

    void testClearToolPolicyFallsBackToDefault()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        pm.setToolPolicy("tool_a", PermissionPolicy::Deny);
        QCOMPARE(pm.getToolPolicy("tool_a"), PermissionPolicy::Deny);

        pm.clearToolPolicy("tool_a");
        QCOMPARE(pm.getToolPolicy("tool_a"), PermissionPolicy::Allow);
    }

    void testEmptyToolNameUsesDefaultPolicy()
    {
        // An empty name is not special-cased into a global override any more;
        // it just misses the override table and lands on the default.
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Allow);
        QCOMPARE(pm.getToolPolicy(""), PermissionPolicy::Allow);

        pm.setToolPolicy("", PermissionPolicy::Deny);
        QCOMPARE(pm.getToolPolicy(""), PermissionPolicy::Deny);
        QCOMPARE(pm.getToolPolicy("any_tool"), PermissionPolicy::Allow);
    }

    void testManyToolsAreIndependent()
    {
        PermissionManager pm;
        pm.setDefaultPolicy(PermissionPolicy::Deny);

        for (int i = 0; i < 100; ++i) {
            pm.setToolPolicy(QStringLiteral("tool_%1").arg(i), PermissionPolicy::Allow);
        }

        for (int i = 0; i < 100; ++i) {
            QCOMPARE(pm.getToolPolicy(QStringLiteral("tool_%1").arg(i)),
                     PermissionPolicy::Allow);
        }
        QCOMPARE(pm.getToolPolicy("tool_100"), PermissionPolicy::Deny);
    }
};

QTEST_MAIN(TestPermissionManager)
#include "test_permissionmanager.moc"
