void TestEmuStock::clientBattleGroundsAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile fixture(QStringLiteral(":/emu/world_yar.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    options.fixtureJson = QString::fromUtf8(fixture.readAll());
    const auto world = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(world);
    options.world = *world;
    QFile file(QStringLiteral(":/emu/scenario_yar.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto source = file.readAll();
    const auto scenario = emu::CombatScript::fromJson(source);
    QVERIFY(scenario);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    QVERIFY(run->playScenario(*scenario, QString::fromUtf8(source)));
    run->step(20'000);
    const auto main = [](AddonRuntime& runtime) {
        return stockPath(runtime, "BattleGrounds", {"MainPanel"});
    };
    const auto* panel = main(*run);
    QVERIFY(panel && run->layout().isShown(*panel));
    const auto* list = childOf(panel, "BattlegroundPoints");
    QVERIFY(childOf(list, "Checkpoint03"));
    QVERIFY(!childOf(list, "Checkpoint04"));
    const auto linked = hoverIn(*run, childOf(list, "Checkpoint01")).description;
    QVERIFY(linked.contains(u"Empire") && linked.contains(u"League") && linked.contains(u"0:10"));
    run->step(10'000);
    const auto* blue = childOf(childOf(panel, "Scores"), "Blue");
    const auto* progress = childOf(blue, "Progress");
    const auto* gauge = childOf(progress, "Gauge");
    const auto& queues = run->world()->queues();
    const auto mark = run->world()->battles().avatarMark();
    const auto score = queues.teamScore(mark);
    const auto* battle = queues.pvpBattle();
    QVERIFY(battle && battle->winCounter > 0 && score > 0);
    QCOMPARE(stockLabel(*run, childOf(progress, "Label")),
             QStringLiteral("%1 / %2").arg(score).arg(battle->winCounter));
    const auto width = [](AddonRuntime& runtime, const model::Widget* widget) {
        return widget ? runtime.layout().rectOf(*widget).value_or(render::Rect{}).w : 0.0F;
    };
    QVERIFY(width(*run, gauge) > 0.0F && width(*run, gauge) <= width(*run, progress));

    const auto* board = stockPath(*run, "MatchMakingScoreBoard", {"ScoreBoard"});
    QVERIFY(board && !run->layout().isShown(*board));
    QVERIFY(clickIn(*run, blue));
    QVERIFY(run->layout().isShown(*board));
    QVERIFY(run->pressBind("ToggleScoreBoard"));
    QVERIFY(!run->layout().isShown(*board));
    const auto grip = centreOf(*run, childOf(panel, "DND"));
    QVERIFY(grip && run->press(grip->x, grip->y));
    run->moveCursor(700.0F, 410.0F);
    run->release(700.0F, 410.0F);
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    const auto moved = centreOf(*replay, childOf(main(*replay), "DND"));
    QVERIFY(moved);
    QCOMPARE(moved->x, 700.0F);
    QCOMPARE(moved->y, 410.0F);
    QCOMPARE(replay->world()->queues().teamScore(mark), score);
    replay->step(30'000);
    QVERIFY(!replay->layout().isShown(*main(*replay)));
    QVERIFY(replay->world()->queues().progress().completed);
    QVERIFY(replay->handlerErrors().empty());

    QVERIFY(!run->evaluate(QStringLiteral("matchMaking.AwayBattleEvent()")));
    run->step(1);
    QVERIFY(!run->layout().isShown(*panel));
    QVERIFY(!run->evaluate(QStringLiteral("matchMaking.ReturnToBattle()")));
    run->step(1);
    QVERIFY(run->layout().isShown(*panel));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientBattleGroundsBoundaryCases() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto ordinary = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(ordinary && ordinary->hasClientHud(), qPrintable(m_error));
    const auto* inactive = stockPath(*ordinary, "BattleGrounds", {"MainPanel"});
    QVERIFY(inactive && !ordinary->layout().isShown(*inactive));

    options.fixtureJson = QStringLiteral(R"json({
        "queues":{"events":[{"sysName":"Field","durationMs":1001,
                  "mechanics":"ENUM_MatchMakingMechanicsType_BATTLEGROUND"}],
                  "currentBattle":"Field","battle":{"elapsedMs":0}},
        "battle":{"checkpoints":[
            {"sysName":"Tower","name":"South","linked":"North","attackersCount":3,"defendersCount":7},
            {"sysName":"North","name":"Gate","owner":"Other",
             "state":"ENUM_RecapturablePlayerSpawnPlaceState_Captured"},
            {"sysName":"Mill","state":"ENUM_RecapturablePlayerSpawnPlaceState_UnderAssault",
             "owner":"Unknown","capturedTimeMs":1001},
            {"sysName":"Mine","state":"ENUM_RecapturablePlayerSpawnPlaceState_AssaultFrozen",
             "capturedTimeMs":2147483647}
        ]}
    })json");
    const auto world = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(world);
    options.world = *world;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto* panel = stockPath(*run, "BattleGrounds", {"MainPanel"});
    const auto* list = childOf(panel, "BattlegroundPoints");
    const auto* first = childOf(list, "Checkpoint01");
    const auto* second = childOf(list, "Checkpoint02");
    const auto* third = childOf(list, "Checkpoint03");
    QVERIFY(first && second && third && !childOf(list, "Checkpoint04"));
    const auto tooltip = hoverIn(*run, first);
    QCOMPARE(tooltip.name, QStringLiteral("South"));
    QVERIFY(tooltip.description.contains(u"Gate") && tooltip.description.contains(u"Other"));
    QVERIFY(tooltip.description.contains(u"3") && tooltip.description.contains(u"7"));
    QVERIFY(hoverIn(*run, second).description.contains(u"—"));
    const auto field = [](const model::Widget* point) {
        return childOf(childOf(point, "Frame"), "Field");
    };
    const auto* timer = childOf(field(second), "Timer");
    const auto* frozen = childOf(field(third), "Timer");
    const auto* clock = childOf(childOf(panel, "DND"), "Clock");
    QVERIFY(stockLabel(*run, timer).contains(u"0:02"));
    QVERIFY(stockLabel(*run, clock).contains(u"0:02"));
    QVERIFY(stockLabel(*run, frozen).contains(u"35791:24"));
    for (const auto* name : {"AttackRed", "AttackBlue"}) {
        const auto* indicator = childOf(field(second), name);
        QVERIFY(indicator && !run->layout().isShown(*indicator));
    }
    run->step(1000);
    QVERIFY(stockLabel(*run, timer).contains(u"0:01"));
    run->step(1);
    QCOMPARE(stockLabel(*run, timer), QStringLiteral("Unknown"));
    QVERIFY(stockLabel(*run, clock).contains(u"0:00"));
    QVERIFY(stockLabel(*run, frozen).contains(u"35791:24"));

    const auto grip = centreOf(*run, childOf(panel, "DND"));
    QVERIFY(grip && run->press(grip->x, grip->y));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.StateUnloadManagedAddon("BattleGrounds")
        common.StateLoadManagedAddon("BattleGrounds")
    )lua")));
    run->release(500.0F, 500.0F);
    run->step(1);
    const auto* fresh = stockPath(*run, "BattleGrounds", {"MainPanel"});
    QVERIFY(fresh && fresh != panel && run->layout().isShown(*fresh));
    const auto* restored = childOf(childOf(fresh, "BattlegroundPoints"), "Checkpoint01");
    QCOMPARE(hoverIn(*run, restored).name, tooltip.name);
    QVERIFY(run->handlerErrors().empty());
}
