void TestEmuStock::clientDeath() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.sparkReturnDelayMs = 2000;
    options.world.sparkCost = 321;
    options.world.avatar.posX = 47;
    QVERIFY(!options.world.group.empty());
    options.world.group.front().name = QStringLiteral("Healer");
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    auto& world = *run->world();
    const auto* panel = stockPath(*run, "Death", {"Death"});
    QVERIFY(panel && !run->layout().isShown(*panel));
    const auto fight = emu::CombatScript::fromJson(R"({
        "steps":[
            {"atMs":1,"do":"death","target":"avatar"},
            {"atMs":2,"do":"resurrect-offer","source":"Healer","durationMs":5000},
            {"atMs":100,"do":"resurrect-offer","source":"Healer","durationMs":5000},
            {"atMs":200,"do":"death","target":"avatar"}
        ]
    })");
    QVERIFY2(fight.has_value(), fight ? "" : qPrintable(fight.error()));
    QVERIFY(run->playScenario(*fight));
    run->step(1);
    QVERIFY(run->layout().isShown(*panel));
    run->step(1);
    const auto* box = stockPath(*run, "ContextUniMessageBox", {"MessageBox"});
    QVERIFY(box && run->layout().isShown(*box));
    QVERIFY(stockLabel(*run, childOf(box, "Text")).contains(QStringLiteral("Healer")));
    QVERIFY(clickIn(*run, childOf(box, "ButtonDecline")));
    QVERIFY(world.avatar().dead && !world.death().offer && !run->layout().isShown(*box));
    run->step(98);
    QVERIFY(run->layout().isShown(*box));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('ContextUniMessageBox') "
                                          "common.StateLoadManagedAddon('ContextUniMessageBox')")));
    run->step(1);
    const auto* fresh = stockPath(*run, "ContextUniMessageBox", {"MessageBox"});
    QVERIFY(fresh && fresh != box && run->layout().isShown(*fresh));
    QVERIFY(clickIn(*run, childOf(fresh, "ButtonAccept")));
    QVERIFY(!world.avatar().dead && !run->layout().isShown(*panel));
    QCOMPARE(world.avatar().posX, 47.0);
    run->step(99);
    QVERIFY(clickIn(*run, childOf(panel, "Button")));
    QVERIFY(world.death().waiting());
    QVERIFY(!run->evaluate(QStringLiteral("common.StateUnloadManagedAddon('Death')")));
    run->step(1000);
    QVERIFY(!run->binding().registry().alive(*panel));
    QVERIFY(!run->evaluate(QStringLiteral("common.StateLoadManagedAddon('Death')")));
    panel = stockPath(*run, "Death", {"Death"});
    QVERIFY(panel && run->layout().isShown(*panel));
    const auto* bar = childOf(panel, "ProgressBar");
    QVERIFY(bar && run->layout().isShown(*bar));
    QCOMPARE(stockLabel(*run, childOf(bar, "ProgressBarLabel")), QStringLiteral("0:01"));
    QVERIFY(stockLabel(*run, childOf(panel, "Text")).contains(QStringLiteral("321")));
    run->step(1000);
    QVERIFY(world.death().ready() && !run->layout().isShown(*bar));
    QVERIFY(clickIn(*run, childOf(panel, "Button")));
    QVERIFY(!world.avatar().dead && !run->layout().isShown(*panel));
    QCOMPARE(world.avatar().health, world.avatar().maxHealth);
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::resurrection() {
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Map;
    options.world.sparkReturnDelayMs = 5000;
    options.world.sparkCost = 100;
    options.world.currencies.clear();
    auto& currency = options.world.currencies.emplace_back();
    currency.sysName = QStringLiteral("myrrh");
    currency.value = 50;
    const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
        local me, myrrh = avatar.GetId(), avatar.GetCurrencyId("myrrh")
        assert(avatar.IsAlive() and not object.IsDead(me))
        assert(avatar.GetSparkCost() == nil and avatar.GetSparkReturnDelay() == nil)
        Global("events", "")
        common.RegisterEventHandler(function(p)
            assert(p.alive == avatar.IsAlive())
            events = events .. (p.alive and "+" or "-")
        end, "EVENT_AVATAR_ALIVE_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.unitId and p.resurrecterName and p.timeOutMs == 20)
            events = events .. "?"
        end, "EVENT_RESURRECT_REQUESTED")
        common.RegisterEventHandler(function(p)
            assert(p.unitId and p.resurrecterName)
            events = events .. "!"
        end, "EVENT_RESURRECT_REJECTED")
        common.RegisterEventHandler(function()
            assert(avatar.IsInRespawn() and avatar.GetTimeAfterRespawn() == 0)
            assert(not object.IsDead(me) and not avatar.IsAlive())
            events = events .. "s"
        end, "EVENT_RESPAWN_STARTED")
        common.RegisterEventHandler(function()
            events = events .. "f"
            avatar.CallSpark()
        end, "EVENT_CALL_SPARK_FAILED")
        common.RegisterEventHandler(function()
            assert(avatar.GetSparkCost() == 30)
            events = events .. "c"
        end, "EVENT_CALL_SPARK_COST_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.id == myrrh and p.delta == -30 and p.sysName == "myrrh")
            assert(avatar.GetCurrencyValue(myrrh).value == 20)
            events = events .. "$"
            avatar.CallSpark()
        end, "EVENT_CURRENCY_VALUE_CHANGED")
        common.RegisterEventHandler(function()
            assert(avatar.IsReadyForFinallyRespawn() and not avatar.IsInRespawn())
            assert(not avatar.IsAlive() and not object.IsDead(me))
            assert(avatar.GetTimeAfterRespawn() == nil and avatar.GetSparkCost() == nil)
            events = events .. "r"
        end, "EVENT_READY_FOR_FINALLY_RESPAWN")
        common.RegisterEventHandler(function()
            assert(avatar.IsAlive() and not avatar.IsReadyForFinallyRespawn())
            events = events .. "g"
        end, "EVENT_RESPAWN_FROM_GRAVEYARD")
    )lua"),
                                             m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    auto& world = *run->world();
    const auto me = world.roster().avatarId();
    const auto source = world.targetSlot();
    QVERIFY(source);
    world.damage(source, me, world.avatar().maxHealth, QStringLiteral("Hit"));
    QCOMPARE(world.avatar().health, 0);
    world.offerResurrection(*source, 20);
    run->step(19);
    QVERIFY(world.death().offer);
    run->step(1);
    QVERIFY(!world.death().offer);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        avatar.ResurrectReply(true)
        avatar.FinallyRespawn()
        assert(events == "-?!" and object.IsDead(avatar.GetId()))
        assert(not avatar.IsInRespawn() and not avatar.IsReadyForFinallyRespawn())
        avatar.Respawn()
        avatar.Respawn()
        avatar.FinallyRespawn()
        avatar.CallSpark()
        assert(avatar.GetSparkCost() == 100 and avatar.GetSparkReturnDelay() == 5000)
        assert(events == "-?!sf")
    )lua")));
    run->step(100);
    world.setSparkCost(30);
    world.setSparkCost(30);
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        assert(avatar.GetTimeAfterRespawn() == 100)
        avatar.CallSpark()
        avatar.CallSpark()
        avatar.FinallyRespawn()
        avatar.FinallyRespawn()
        assert(events == "-?!sfc$r+g")
    )lua")));
    world.setVitality(me, emu::WorldHost::Vitality::Dead);
    world.offerResurrection(*source, 20);
    QVERIFY(!run->evaluate(QStringLiteral("avatar.ResurrectReply(true)")));
    run->step(5000);
    QVERIFY(!run->evaluate(QStringLiteral("assert(events == '-?!sfc$r+g-?+')")));
    QCOMPARE(world.avatar().health, world.avatar().maxHealth);
    QCOMPARE(world.settings().currencies.front().value, 20);
    QVERIFY(run->handlerErrors().empty());
}
