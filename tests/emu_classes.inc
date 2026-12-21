void TestEmuStock::classEffectsAndEvents() {
    QVERIFY(!emu::CombatScript::fromJson(R"({"steps":[{"do":"barrier","id":1}]})"));
    QVERIFY(!emu::CombatScript::fromJson(R"({"steps":[
        {"do":"contact","sysName":"PSIONIC_CONTACT_NORMAL","target":"target","durationMs":0.5}
    ]})"));
    const auto custom = emu::WorldFixture::fromJson(R"json({
        "avatar":{"className":"BARD"}, "classActionPreset":true,
        "spells":[{"name":"Соло","sysName":"Custom","imageRef":"CustomIcon"}]
    })json");
    QVERIFY(custom);
    QCOMPARE(custom->actions.front().sysName, QStringLiteral("Custom"));
    QVERIFY(!custom->spells.front().needsTarget && custom->spells.front().classVariable.isEmpty());
    const auto parsed = emu::WorldFixture::fromJson(R"json({
        "avatar":{"name":"Avatar","className":"BARD"}, "target":{"name":"Test"},
        "sheet":{"variables":[{"sysName":"Drive","value":-4,"minValue":-5,"maxValue":12}]},
        "spells":[{"sysName":"TestCast","prepareDurationMs":100,"classVariable":"Drive",
                   "classDelta":-3,"needsTarget":true,"ignoreGlobalCooldown":true}]
    })json");
    QVERIFY(parsed);
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Map;
    options.world = *parsed;
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        Global("total", 0)
        Global("changes", 0)
        local id = avatar.GetVariables()[0]
        common.RegisterEventHandler(function(p)
            assert(p.id == id and p.sysName == "Drive")
            local v = avatar.GetVariableInfo(p.id)
            assert(v.value == avatar.GetVariableInfo("Drive").value)
            total = total + p.delta
            changes = changes + 1
        end, "EVENT_VARIABLE_VALUE_CHANGED")
    )lua"),
                                             m_error);
    QVERIFY2(run, qPrintable(m_error));
    auto& host = *run->world();
    QVERIFY(host.startCasting(0));
    run->step(50);
    QVERIFY(host.stopCasting(QStringLiteral("TestCast")));
    run->step(100);
    const auto target = host.targetSlot();
    QVERIFY(host.startCasting(0));
    host.setTargetSlot({});
    run->step(100);
    QVERIFY(!host.startCasting(0));
    host.setTargetSlot(target);
    QVERIFY(host.startCasting(0));
    run->step(99);
    QVERIFY(!run->evaluate(QStringLiteral("assert(changes == 0)")));
    run->step(101);
    QVERIFY(!run->evaluate(QStringLiteral("assert(changes == 1 and total == -1)")));
    host.setVitality(host.roster().avatarId(), emu::WorldHost::Vitality::Dead);
    QVERIFY(!host.startCasting(0));
    QVERIFY(host.setClassVariable(QStringLiteral("Drive"), 999));
    QVERIFY(!host.setClassVariable(QStringLiteral("Drive"), 13));
    QVERIFY(!run->evaluate(QStringLiteral("assert(changes == 2 and total == 16)")));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientClassLifecycle() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.gameRoot = io::toPath(root);
    options.stockUi = io::StockUiSource::Client;
    const auto source = io::ClientInterface::open(options.gameRoot);
    QVERIFY(source);
    for (int i = 0; i < 8; ++i) {
        const auto key = (*source)->classBinding(i);
        QVERIFY(key);
        QVERIFY(key->keys.contains(QStringLiteral("Shift+%1").arg(i + 1)));
    }
    const auto json = emu::demoClassWorld(QStringLiteral("WARLOCK"));
    options.fixtureJson = QString::fromUtf8(json);
    options.world = *emu::WorldFixture::fromJson(json);
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        Global("forms", 0)
        common.RegisterEventHandler(function() forms = forms + 1 end, "EVENT_AVATAR_CLASS_FORM_CHANGED")
    )lua"),
                                             m_error);
    QVERIFY2(run, qPrintable(m_error));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        local states = {}
        for _, row in pairs(common.GetStateManagedAddons()) do states[row.name] = row.state end
        assert(states.ClassAddonWarlock == 3 and states.ClassAddonMage == 1)
        assert(states.ProcsVisualization == 3 and states.MageEnergyInstability3 == nil)
        common.StateLoadManagedAddon("ClassAddonMage")
        assert(not common.GetAddonMainForm("ClassAddonMage"):IsVisibleEx())
        common.StateUnloadManagedAddon("ClassAddonWarlock")
        assert(not common.GetAddonMainForm("ClassAddonWarlock"))
    )lua")));
    QVERIFY(run->binding().makeStockForm("MageEnergyInstability3") == nullptr);
    QVERIFY(!run->pressBind("class_action_01"));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.StateLoadManagedAddon("ClassAddonWarlock")
        common.StateReloadManagedAddon("ClassAddonWarlock")
        common.StateReloadManagedAddon("Plates")
        common.StateReloadManagedAddon("ProcsVisualization")
        binding.StartRebind("mission_class_actions", "class_action_01", 0)
    )lua")));
    run->pressKeyStroke(QStringLiteral("F8"), {}, emu::InputEntry::KeyRepeat::First);
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    run->pressKeyStroke(QStringLiteral("Shift+1"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(run->world()->avatar().characterForm, QStringLiteral("HumanForm"));
    run->pressKeyStroke(QStringLiteral("F8"), {}, emu::InputEntry::KeyRepeat::First);
    QCOMPARE(run->world()->avatar().characterForm, QStringLiteral("Incubus"));
    QVERIFY(!run->evaluate(QStringLiteral("assert(forms == 1)")));
    QVERIFY(run->handlerErrors().empty());
}
