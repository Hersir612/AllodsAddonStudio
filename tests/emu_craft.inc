void TestEmuStock::clientCraftAndReplay() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile file(QStringLiteral(":/emu/world_workshop.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    options.fixtureJson = QString::fromUtf8(file.readAll());
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    const auto script = QStringLiteral(R"lua(
        Global("rolls", 0)
        Global("finished", 0)
        common.RegisterEventHandler(function(p)
            rolls = rolls + 1
            local state, dice = craft.DiceCraftState(), craft.DiceCraftGetCurrentDices()
            assert(state.inGame and p.rerollsLeft == state.rerollsLeft)
            for i = 0, 2 do assert(dice[i] == p.dices[i]) end
            assert(p.isCurced == false and p.skillId == avatar.GetActiveCraftingSkill())
        end, "EVENT_DICE_CRAFT_STATUS_CHANGED")
        common.RegisterEventHandler(function()
            finished = finished + 1
            assert(not craft.DiceCraftState().inGame)
        end, "EVENT_DICE_CRAFT_FINISHED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && m_error.isEmpty(), qPrintable(m_error));
    const auto key = [&](const char* name) {
        run->pressKeyStroke(QString::fromLatin1(name), {}, emu::InputEntry::KeyRepeat::First);
    };
    const auto* main = stockPath(*run, "CraftV22", {"Craft"});
    QVERIFY(main && !run->layout().isShown(*main));
    key("Shift+K");
    QVERIFY(run->layout().isShown(*main));
    const auto& craft = run->world()->craft();
    const auto* book = childOf(childOf(main, "Action"), "Recipes");
    const auto* cells = childOf(childOf(book, "RecipeList"), "ComponentsPanel");
    QVERIFY(clickIn(*run, childOf(cells, "ComponentItem0")));
    QCOMPARE(craft.dicePlacedItems().size(), 1U);
    QVERIFY(clickIn(*run, childOf(cells, "ComponentItem0")));
    QVERIFY(craft.dicePlacedItems().empty());
    QVERIFY(clickIn(*run, childOf(book, "Fill")));
    QCOMPARE(craft.dicePlacedItems().size(), 3U);
    QVERIFY(!craft.diceGameStarted());
    QVERIFY(clickIn(*run, childOf(book, "StartButton")));
    QVERIFY(craft.diceGameStarted());
    const auto* board = childOf(childOf(childOf(main, "Action"), "GameWindow"), "GamePanel");
    QVERIFY(board && run->layout().isShown(*board));
    const auto first = craft.diceCurrentDices().at(0);
    QVERIFY(clickIn(*run, childOf(childOf(board, "GameDicePanel"), "Die0")));
    QCOMPARE(craft.diceLockedSlots().size(), 1U);
    QVERIFY(clickIn(*run, childOf(childOf(board, "Toolbar"), "RerollButton")));
    QCOMPARE(craft.rerollsLeft(), 1);
    QCOMPARE(craft.diceCurrentDices().at(0), first);
    QVERIFY(clickIn(*run, childOf(childOf(board, "InsightPanel"), "InsightButton")));
    QCOMPARE(craft.inspiration(craft.diceRecipes().front()), 0);
    key("Esc");
    QVERIFY(!run->layout().isShown(*main));
    key("Shift+K");
    QVERIFY(run->layout().isShown(*board));
    const auto product = craft.diceProduct();
    QVERIFY(clickIn(*run, childOf(board, "TakeButton")));
    QVERIFY(!craft.diceGameStarted());
    QVERIFY(craft.dicePlacedItems().empty());
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay && m_error.isEmpty(), qPrintable(m_error));
    replay->replay(*journal);
    QCOMPARE(replay->journal().toText(), run->journal().toText());
    for (auto* session : {run.get(), replay.get()}) {
        QVERIFY(!session->evaluate(QStringLiteral("assert(rolls == 2 and finished == 1)")));
        QVERIFY(session->handlerErrors().empty());
        auto& world = *session->world();
        QVERIFY(!world.inventoryItem(QStringLiteral("Item_Herb")));
        const auto id = world.inventoryItem(product.sysName);
        QVERIFY(id);
        QCOMPARE(world.items().find(*id)->count, product.count);
    }
    QVERIFY(!run->evaluate(QStringLiteral("common.StateReloadManagedAddon('CraftV22')")));
    run->step(1);
    const auto* again = stockPath(*run, "CraftV22", {"Craft"});
    QVERIFY(again && again != main);
    key("Shift+K");
    QVERIFY(run->layout().isShown(*again));
    QVERIFY(clickIn(*run, childOf(childOf(childOf(again, "Action"), "Recipes"), "HelpButton")));
    QVERIFY(!craft.diceActive());
}
