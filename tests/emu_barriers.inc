void TestEmuStock::classBarrierEvents() {
    const auto startClass = [this](const QString& name, const QString& script) {
        emu::RunOptions options;
        options.stockUi = io::StockUiSource::Map;
        options.world.avatar.className = name;
        options.world.stalkerBarriers.clear();
        options.world.warriorDamagePool = 0;
        options.world.warriorDamagePoolLimit = 0;
        return testsupport::startAddon(*m_addon, options, script, m_error);
    };
    const auto paladin = startClass(QStringLiteral("PALADIN"), QStringLiteral(R"lua(
        Global("changes", 0)
        common.RegisterEventHandler(function()
            changes = changes + 1
            if changes == 3 then
                local b = avatar.GetBarriersInfo()
                assert(b[0].remainingTimeMs == 0 and b[0].damage == 0)
                assert(b[3].remainingTimeMs == 75 and b[3].damage == 234)
            end
        end, "EVENT_AVATAR_BARRIERS_CHANGED")
    )lua"));
    QVERIFY2(paladin, qPrintable(m_error));
    QVERIFY(!paladin->world()->setBarrier(0, 100, 25));
    QVERIFY(!paladin->world()->setBarrier(5, 100, 25));
    QVERIFY(paladin->world()->setBarrier(1, 123, 25));
    QVERIFY(paladin->world()->setBarrier(4, 234, 100));
    QVERIFY(paladin->world()->setBarrier(4, 234, 100));
    paladin->step(100);
    QVERIFY(!paladin->evaluate(QStringLiteral(R"lua(
        local b = avatar.GetBarriersInfo()
        assert(changes == 4 and b[3].damage == 0 and b[4] == nil)
    )lua")));
    QVERIFY(paladin->handlerErrors().empty());

    const auto stalker = startClass(QStringLiteral("STALKER"), QStringLiteral(R"lua(
        Global("events", "")
        local function listen(name, marker)
            common.RegisterEventHandler(function() events = events .. marker end,
                "EVENT_AVATAR_STALKER_DAMAGE_POOL_" .. name)
        end
        listen("ADDED", "A")
        listen("CHANGED", "C")
        listen("REMOVED", "R")
    )lua"));
    QVERIFY2(stalker, qPrintable(m_error));
    const auto wounds = emu::CombatScript::fromJson(R"json({"steps":[
        {"atMs":10, "do":"barrier", "id":8, "amount":201, "durationMs":50},
        {"atMs":10, "do":"barrier", "id":9, "amount":202, "durationMs":80},
        {"atMs":20, "do":"barrier", "id":9, "amount":203, "durationMs":80}
    ]})json");
    QVERIFY(wounds);
    QVERIFY(stalker->playScenario(*wounds));
    stalker->step(60);
    QVERIFY(!stalker->evaluate(QStringLiteral(R"lua(
        local b = avatar.GetStalkerDamagePoolInfo()
        assert(events == "ACCC" and #b == 1 and b[1].internalId == 9)
        assert(b[1].damage == 203 and b[1].resolveTime == 40)
    )lua")));
    stalker->step(40);
    QVERIFY(!stalker->evaluate(
        QStringLiteral("assert(events == 'ACCCR' and avatar.GetStalkerDamagePoolInfo() == nil)")));
    QVERIFY(stalker->handlerErrors().empty());

    const auto warrior = startClass(QStringLiteral("WARRIOR"), QStringLiteral(R"lua(
        Global("added", nil)
        Global("changed", nil)
        Global("removed", nil)
        common.RegisterEventHandler(function() added = avatar.GetWarriorDamagePoolInfo() end,
            "EVENT_AVATAR_WARRIOR_DAMAGE_POOL_ADDED")
        common.RegisterEventHandler(function(p) changed = p end, "EVENT_AVATAR_WARRIOR_DAMAGE_POOL_CHANGED")
        common.RegisterEventHandler(function() removed = true end, "EVENT_AVATAR_WARRIOR_DAMAGE_POOL_REMOVED")
    )lua"));
    QVERIFY2(warrior, qPrintable(m_error));
    QVERIFY(!warrior->world()->setBarrier(1, -1, 50));
    QVERIFY(warrior->world()->setBarrier(1, 20, 50));
    QVERIFY(warrior->world()->setBarrier(1, 70, 50));
    QVERIFY(warrior->world()->setBarrier(1, 0, 0));
    QVERIFY(!warrior->evaluate(QStringLiteral(R"lua(
        assert(added.value == 20 and added.limit == 50)
        assert(changed.value == 50 and changed.limit == 50)
        assert(removed and avatar.GetWarriorDamagePoolInfo() == nil)
        assert(avatar.GetWarriorCombatAdvantage == nil)
    )lua")));
    QVERIFY(warrior->handlerErrors().empty());
}

void TestEmuStock::clientBarrierPanels() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.avatar.className = QStringLiteral("WARRIOR");
    options.world.sheet.variables = {{.sysName = QStringLiteral("WarriorCombatAdvantage"),
                                      .name = {},
                                      .value = 20,
                                      .minValue = 10,
                                      .maxValue = 30}};
    auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto* advantage = stockPath(*run, "ClassAddonWarrior", {"MainPanel", "Advantage"});
    const auto* gauge = childOf(advantage, "Gauge");
    const auto* fire = childOf(advantage, "Fire");
    QVERIFY(gauge && fire);
    const auto* animation =
        dynamic_cast<const model::WidgetLayerAnimatedTexture*>(fire->BackLayer.target);
    QVERIFY(animation);
    QCOMPARE(animation->delayMs, 33);
    QCOMPARE(animation->frames.size(), std::size_t{15});
    QVERIFY(!animation->frames.front().textureItem.empty());
    QCOMPARE(gauge->Placement.X.Size.value_or(0.0F), 87.5F);
    QVERIFY(!run->layout().isShown(*fire));
    QVERIFY(run->world()->setClassVariable(QStringLiteral("WarriorCombatAdvantage"), 30));
    QVERIFY(run->world()->setBarrier(1, 100, 400));
    run->step(1);
    QVERIFY(run->layout().isShown(*fire));
    const auto* pool = stockPath(*run, "ClassAddonWarrior", {"MainPanel", "DamagePool"});
    QCOMPARE(stockLabel(*run, childOf(pool, "Value")), QStringLiteral("100/400"));

    options.world.avatar.className = QStringLiteral("PALADIN");
    options.world.sheet.variables = {
        {.sysName = QStringLiteral("PurityCanon"), .name = {}, .value = 1, .maxValue = 3}};
    run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto* canons = stockPath(*run, "ClassAddonPaladin", {"PaladinPanel", "PurityCanons"});
    const auto* first = childOf(canons, "Canon01");
    const auto* second = childOf(canons, "Canon02");
    QVERIFY(first && second);
    QVERIFY(run->layout().isShown(*first));
    QVERIFY(!run->layout().isShown(*second));
    QVERIFY(run->world()->setBarrier(4, 325, 2100));
    run->step(100);
    const auto* slot =
        stockPath(*run, "ClassAddonPaladin", {"PaladinPanel", "Barriers", "Barrier04"});
    const auto* red = childOf(slot, "Red");
    QVERIFY(red && run->layout().isShown(*red));
    QCOMPARE(stockLabel(*run, childOf(slot, "Value")), QStringLiteral("325"));
    QCOMPARE(stockLabel(*run, childOf(slot, "Timer")), QStringLiteral("2с"));
    run->step(2000);
    QVERIFY(!run->layout().isShown(*red));

    options.world.avatar.className = QStringLiteral("STALKER");
    options.world.stalkerDamagePoolMs = 10000;
    options.world.stalkerBarriers.clear();
    options.world.sheet.variables = {
        {.sysName = QStringLiteral("MaterielEnergyType"), .name = {}, .value = 9, .maxValue = 20}};
    run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run, qPrintable(m_error));
    const auto* belt = stockPath(*run, "StalkerCartridgeBelt2", {"MainPanel", "BattleWounds"});
    const auto* item = stockPath(*run, "StalkerCartridgeBelt2", {"BattleWoundItem"});
    QVERIFY(item && !run->layout().isShown(*item));
    const auto* materiel = stockPath(*run, "Plates", {"Avatar", "StalkerMateriel"});
    QVERIFY(materiel && run->layout().isShown(*materiel));
    QVERIFY(run->world()->setBarrier(1, 100, 1100));
    QVERIFY(run->world()->setBarrier(2, 200, 1900));
    run->step(100);
    const auto* group = childOf(belt, "Wound1Group");
    QVERIFY(group && run->layout().isShown(*group));
    run->step(1000);
    QVERIFY(!run->layout().isShown(*group));
    const auto* single = childOf(belt, "Wound1");
    QVERIFY(single && run->layout().isShown(*single));
    run->step(800);
    QVERIFY(!run->layout().isShown(*single));
    QVERIFY(run->handlerErrors().empty());
}
