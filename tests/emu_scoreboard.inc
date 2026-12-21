void TestEmuStock::clientScoreBoardAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.world.currentBattle = QStringLiteral("Event_Battleground_Yar");
    auto& progress = options.world.battleProgress;
    progress.exists = true;
    for (int i = 0; i < 16; ++i) {
        emu::FixtureBattleMember member;
        member.name = QStringLiteral("Player %1").arg(i, 2, 10, QChar(u'0'));
        member.raceClass = QStringLiteral("Scout");
        member.mark = i < 8 ? QStringLiteral("League") : QStringLiteral("Empire");
        // Legacy scores without a sysName still resolve via their localized name.
        emu::BattleScore score;
        score.name = QStringLiteral("Убийства");
        score.amount = i;
        member.achievements.push_back(score);
        progress.members.push_back(std::move(member));
    }
    const auto script = QStringLiteral(R"lua(
        Global("moves", 0)
        common.RegisterEventHandler(function()
            moves = moves + 1
            assert(matchMaking.CanReturnToBattle() == (moves == 1))
        end, "EVENT_MATCH_MAKING_BATTLE_STATE_CHANGED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* main = stockPath(*run, "MatchMakingScoreBoard", {"ScoreBoard"});
    QVERIFY(main && !run->layout().isShown(*main));
    key("Shift+B");
    QVERIFY(run->layout().isShown(*main));
    const auto* list = childOf(childOf(main, "Scores"), "Container");
    const auto* first = childOf(childOf(childOf(list, "Item01"), "Name"), "Label");
    const auto* sort = childOf(childOf(childOf(list, "Columns"), "kills"), "SortButton");
    QVERIFY(stockLabel(*run, first).contains(QStringLiteral("Player 00")));
    QVERIFY(stockLabel(*run, first).contains(QStringLiteral("Scout")));
    QVERIFY(clickIn(*run, sort));
    QVERIFY(stockLabel(*run, first).contains(QStringLiteral("Player 15")));
    const auto point = centreOf(*run, first);
    QVERIFY(point);
    QVERIFY(run->wheel(point->x, point->y, AddonRuntime::WheelDirection::Down));
    QVERIFY(stockLabel(*run, first).contains(QStringLiteral("Player 14")));
    QVERIFY(clickIn(*run, sort));
    QVERIFY(stockLabel(*run, first).contains(QStringLiteral("Player 00")));
    QCOMPARE(run->world()->queues().progress().members.front().name, QStringLiteral("Player 00"));
    const auto* leave = childOf(main, "Leave");
    QVERIFY(clickIn(*run, leave));
    QVERIFY(run->world()->queues().away());
    QVERIFY(clickIn(*run, leave));
    QVERIFY(!run->world()->queues().away());
    key("Esc");
    QVERIFY(!run->layout().isShown(*main));
    QVERIFY(run->pressBind("ToggleScoreBoard"));
    QVERIFY(clickIn(*run, childOf(childOf(main, "GoldenCorner"), "CornerCross")));
    QVERIFY(!run->layout().isShown(*main));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    QVERIFY(!run->evaluate(QStringLiteral("assert(moves == 2)")));
    QVERIFY(!replay->evaluate(QStringLiteral("assert(moves == 2)")));
    QVERIFY(run->handlerErrors().empty() && replay->handlerErrors().empty());

    QVERIFY(
        !run->evaluate(QStringLiteral("binding.StartRebind('Interface','ToggleScoreBoard',0)")));
    key("F8");
    QVERIFY(!run->evaluate(QStringLiteral("binding.ApplyRebind()")));
    key("Shift+B");
    QVERIFY(!run->layout().isShown(*main));
    key("F8");
    QVERIFY(run->layout().isShown(*main));
}

void TestEmuStock::clientScoreBoardResults() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile world(QStringLiteral(":/emu/world_yar.json"));
    QVERIFY(world.open(QIODevice::ReadOnly));
    options.fixtureJson = QString::fromUtf8(world.readAll());
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    QFile fight(QStringLiteral(":/emu/scenario_yar.json"));
    QVERIFY(fight.open(QIODevice::ReadOnly));
    const auto scenario = emu::CombatScript::fromJson(fight.readAll());
    QVERIFY(scenario);
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto* main = stockPath(*run, "MatchMakingScoreBoard", {"ScoreBoard"});
    QVERIFY(main && !run->layout().isShown(*main));
    QVERIFY(run->playScenario(*scenario));
    run->step(59'999);
    QVERIFY(!run->layout().isShown(*main));
    run->step(1);
    QVERIFY(run->layout().isShown(*main));
    const auto* scores = childOf(main, "Scores");
    const auto* winner = childOf(childOf(scores, "Header"), "Winner");
    QVERIFY(winner && run->layout().isShown(*winner));
    QVERIFY(stockLabel(*run, winner).contains(run->world()->queues().progress().winnerMark));
    QCOMPARE(stockLabel(*run, childOf(scores, "Time")), QStringLiteral("1:00"));
    const auto* leave = childOf(main, "Leave");
    QVERIFY(leave && !run->layout().isShown(*leave));
    QVERIFY(run->pressBind("ToggleScoreBoard"));
    run->step(1000);
    QVERIFY(!run->layout().isShown(*main));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.StateUnloadManagedAddon("MatchMakingScoreBoard")
        common.StateLoadManagedAddon("MatchMakingScoreBoard")
    )lua")));
    run->step(1);
    const auto* loaded = stockPath(*run, "MatchMakingScoreBoard", {"ScoreBoard"});
    QVERIFY(loaded && loaded != main && !run->layout().isShown(*loaded));
    QVERIFY(run->pressBind("ToggleScoreBoard"));
    QVERIFY(run->layout().isShown(*loaded));
    QCOMPARE(stockLabel(*run, childOf(childOf(loaded, "Scores"), "Time")), QStringLiteral("1:00"));
    QVERIFY(run->handlerErrors().empty());
}

void TestEmuStock::clientScoreBoardPartialData() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto ordinary = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(ordinary && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(!ordinary->pressBind("ToggleScoreBoard"));

    options.world.currentBattle = QStringLiteral("Event_Battleground_Yar");
    auto& progress = options.world.battleProgress;
    progress.exists = true;
    progress.round = std::numeric_limits<int>::max();
    auto& member = progress.members.emplace_back();
    member.present = false;
    member.unitName = QStringLiteral("<missing>");
    const auto event = std::ranges::find(options.world.instancedEvents, options.world.currentBattle,
                                         &emu::FixtureInstancedEvent::sysName);
    QVERIFY(event != options.world.instancedEvents.end());
    QVERIFY(!event->achievements.empty());
    event->achievements.front().showInTable = false;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    QVERIFY(run->pressBind("ToggleScoreBoard"));
    const auto* list =
        stockPath(*run, "MatchMakingScoreBoard", {"ScoreBoard", "Scores", "Container"});
    const auto* kills = childOf(childOf(list, "Columns"), "kills");
    const auto* name = childOf(childOf(list, "Item01"), "Name");
    const auto* online = childOf(name, "Online");
    const auto* next = childOf(list, "Item02");
    QVERIFY(kills && !run->layout().isShown(*kills));
    QVERIFY(online && !run->layout().isShown(*online));
    QVERIFY(next && !run->layout().isShown(*next));
    QCOMPARE(stockLabel(*run, childOf(name, "Label")), member.unitName);
    QVERIFY(run->handlerErrors().empty());
}
