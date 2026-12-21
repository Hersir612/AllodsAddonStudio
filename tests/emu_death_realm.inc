void TestEmuStock::deathRealm() {
    QVERIFY(!emu::WorldFixture::fromJson(R"({"respawnPoint":{"posX":0}})"));
    for (const auto* invalid :
         {R"({"steps":[{"do":"spark-cost","amount":[1,-2]}]})",
          R"({"steps":[{"do":"points-announce","text":1}]})",
          R"({"steps":[{"do":"resurrect-offer","source":"a","durationMs":1e30}]})"})
        QVERIFY(!emu::CombatScript::fromJson(invalid));

    QFile fixture(QStringLiteral(":/emu/world_purgatory.json"));
    QFile timeline(QStringLiteral(":/emu/scenario_purgatory.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly) && timeline.open(QIODevice::ReadOnly));
    emu::RunOptions options;
    options.fixtureJson = QString::fromUtf8(fixture.readAll());
    const auto parsed = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    const auto script = emu::CombatScript::fromJson(timeline.readAll());
    QVERIFY(parsed && script);
    options.stockUi = io::StockUiSource::Map;
    options.world = *parsed;
    const auto listener = QStringLiteral(R"lua(
        local zone = cartographer.GetCurrentZoneInfo
        local home = assert(zone().zonesMapId)
        local me = avatar.GetId()
        local enemy = avatar.GetTarget()
        common.RegisterEventHandler(function()
            local current = zone()
            if current.sysZoneName == "DeathRealm" then
                assert(current.zonesMapId == nil and unit.GetZonesMapId(me) == nil)
                assert(cartographer.GetCurrentMapInfo().mapSysName == "DeathRealm")
                assert(cartographer.GetObjectGeodata(me, home) == nil)
                assert(cartographer.GetMapGeodata(home) == nil)
                assert(next(cartographer.GetMapMarkers(home)) == nil)
                assert(not cartographer.GetCurrentZoneAttributes().Capital)
                local nearby = avatar.GetUnitList()
                assert(#nearby == 1 and unit.CanUse(nearby[1]))
                assert(avatar.GetContextActionInfo(avatar.GetContextActions()[1]).objectId == nearby[1])
                assert(unit.GetZonePvPType(me) == ZONE_TYPE_GRAVEYARD)
                assert(not unit.CanSelectTarget(enemy))
                assert(object.GetInteractorInfo(nearby[1]).extended[INTERACTION_SOUL_MASTER])
            else
                assert(current.zonesMapId == home and unit.GetZonesMapId(me) == home)
                assert(cartographer.GetObjectGeodata(me, home))
                assert(cartographer.GetMapMarkers(home)[0])
                assert(cartographer.GetCurrentZoneAttributes().Capital)
            end
            LogInfo(current.sysZoneName)
        end, "EVENT_AVATAR_MAP_CHANGED")
    )lua");
    const auto continued = emu::CombatScript::fromJson(R"({"steps":[
        {"atMs":1,"do":"damage","target":"target","amount":100000},
        {"atMs":2,"do":"death","target":"target"},
        {"atMs":3,"do":"despawn","target":"target"}
    ]})");
    QVERIFY(continued);
    for (const int step : {18'000, 137}) {
        const auto run = testsupport::startAddon(*m_addon, options, listener, m_error);
        QVERIFY2(run, qPrintable(m_error));
        QVERIFY(run->playScenario(*script));
        for (int time = 0; time < 18'000; time += step)
            run->step(std::min(step, 18'000 - time));
        auto& world = *run->world();
        QVERIFY(world.avatar().dead && !world.death().offer);
        world.respawn();
        QVERIFY(world.death().waiting());
        QVERIFY(!world.maps().current());
        QVERIFY(run->playScenario(*continued));
        run->step(3);
        QVERIFY(world.soulMaster() && world.targetSlot() == world.soulMaster());
        QCOMPARE(world.contextActions().size(), 1U);
        QVERIFY(world.useContextAction(world.contextActions().front().index));
        QVERIFY(world.npc().interactionsKnown());
        run->step(29'997);
        QVERIFY(world.death().ready());
        world.finallyRespawn();
        QCOMPARE(world.avatar().posX, 1150.0);
        QVERIFY(!world.npc().interlocutor());
        QVERIFY(run->handlerErrors().empty());
        QCOMPARE(saidBy(*run),
                 QStringList({QStringLiteral("DeathRealm"), QStringLiteral("Novograd")}));
    }

    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        return;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    QVERIFY(run->playScenario(*script));
    run->step(3300);
    const auto button = [](AddonRuntime& runtime) {
        return stockPath(runtime, "Death", {"Death", "Button"});
    };
    QVERIFY(clickIn(*run, button(*run)));
    QVERIFY(run->world()->death().waiting());
    QVERIFY(run->pressBind("Interact"));
    const auto* row = stockPath(*run, "NpcTalk", {"TalkPanel", "TalkListPanel", "TalkEntry01"});
    QVERIFY(clickIn(*run, row));
    QVERIFY(run->world()->death().waiting());
    run->step(15'000);
    QCOMPARE(run->world()->settings().sparkCost, 50);
    QVERIFY(clickIn(*run, row));
    QVERIFY(run->world()->death().ready());
    QVERIFY(clickIn(*run, button(*run)));
    QCOMPARE(run->world()->settings().currencies.front().value, 50);
    QCOMPARE(run->world()->avatar().posX, 1150.0);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->world()->avatar().posX, 1150.0);
    QCOMPARE(replay->world()->settings().currencies.front().value, 50);
    QVERIFY(!replay->world()->avatar().dead);
}
