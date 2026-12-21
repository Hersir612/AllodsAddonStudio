void TestEmuStock::clientAlchemyAndReplay() {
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
        Global("logAlchemy", "")
        common.RegisterEventHandler(function()
            assert(avatar.GetActiveCraftingSkill() == avatar.GetAlchemyInfo().id)
            logAlchemy = logAlchemy .. "start"
        end, "EVENT_ALCHEMY_STARTED")
        common.RegisterEventHandler(function(p)
            assert(p.placed and avatar.GetAlchemyDrumInfo(p.slot).itemId)
            logAlchemy = logAlchemy .. p.slot
        end, "EVENT_ALCHEMY_ITEM_PLACED")
        common.RegisterEventHandler(function()
            assert(avatar.GetAlchemyInfo().reactionInited)
            logAlchemy = logAlchemy .. "react"
        end, "EVENT_ALCHEMY_REACTION_FINISHED")
        common.RegisterEventHandler(function()
            logAlchemy = logAlchemy .. "bag"
        end, "EVENT_INVENTORY_CHANGED")
        common.RegisterEventHandler(function(p)
            assert(p.isSuccess and not avatar.GetAlchemyInfo().active)
            logAlchemy = logAlchemy .. "ok"
        end, "EVENT_ALCHEMY_CANCELED")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    const auto* main = stockPath(*run, "AlchemyV2", {"MainFrame"});
    QVERIFY(main && !run->layout().isShown(*main));
    run->pressKeyStroke(QStringLiteral("Shift+H"), {}, emu::InputEntry::KeyRepeat::First);
    const auto* body = childOf(main, "Alchemy");
    const auto* list = childOf(body, "RecipeList");
    QVERIFY(list && run->layout().isShown(*list));
    QVERIFY(clickIn(*run, childOf(childOf(list, "Controls"), "StartButton")));
    const auto* game = childOf(body, "Game");
    QVERIFY(game && run->layout().isShown(*game));
    const auto& world = *run->world();
    QVERIFY(world.alchemyReady());
    const auto* burn = childOf(childOf(game, "Controls"), "BurnButton");
    QVERIFY(clickIn(*run, burn));
    QVERIFY(world.settings().alchemy.reactionInited);
    QVERIFY(run->pressBind("ToggleAlchemy"));
    QVERIFY(!run->layout().isShown(*main));
    QVERIFY(run->pressBind("ToggleAlchemy"));
    QVERIFY(run->layout().isShown(*game));
    const auto* view = childOf(game, "View");
    const auto* bar = childOf(childOf(view, "Rolls"), "Bar02");
    QVERIFY(clickIn(*run, childOf(childOf(bar, "RollTube"), "ActionDown")));
    QCOMPARE(world.alchemyTurnsLeft(), 2);
    const auto* result = childOf(childOf(view, "Results"), "Result03");
    QVERIFY(clickIn(*run, childOf(childOf(result, "Slot"), "Button")));
    QVERIFY(world.settings().alchemy.finished);
    QVERIFY(clickIn(*run, burn));
    QVERIFY(!run->layout().isShown(*main));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    const auto replay = testsupport::startAddon(*m_addon, options, script, m_error);
    QVERIFY2(replay, qPrintable(m_error));
    replay->replay(*journal);
    for (auto* session : {run.get(), replay.get()}) {
        QVERIFY(session->handlerErrors().empty());
        QVERIFY(!session->evaluate(QStringLiteral("assert(logAlchemy == 'start01reactbagok')")));
        const auto& items = session->world()->items();
        const auto count = [&](int slot) {
            const auto id = items.at(emu::ItemContainer::Inventory, slot);
            const auto* item = id ? items.find(*id) : nullptr;
            return item ? item->count : 0;
        };
        QCOMPARE(count(2), 1);
        QCOMPARE(count(3), 2);
        QCOMPARE(count(4), 10);
    }
}

void TestEmuStock::clientWorkshopToolsAndCancellation() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    QFile file(QStringLiteral(":/emu/world_workshop.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto fixture = emu::WorldFixture::fromJson(file.readAll());
    QVERIFY(fixture);
    options.world = *fixture;
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    auto& world = *run->world();
    QVERIFY(run->pressBind("ToggleBag"));
    const auto* row = stockPath(*run, "ContextBag", {"Bag", "Area", "SlotLine01"});
    using enum AddonRuntime::MouseButton;
    QVERIFY(clickIn(*run, childOf(row, "Item01"), Right));
    QVERIFY(world.craft().diceActive());
    QVERIFY(clickIn(*run, childOf(row, "Item03"), Right));
    QCOMPARE(world.craft().dicePlacedItems().size(), 1U);
    QVERIFY(run->pressBind("ToggleCraft"));
    QVERIFY(!run->pressBind("ToggleAlchemy"));
    const auto tool = world.inventoryItem(world.settings().craftTool);
    QVERIFY(tool);
    world.items().detach(*tool);
    QVERIFY(run->pressBind("ToggleCraft"));
    QVERIFY(
        clickIn(*run, stockPath(*run, "CraftV22", {"Craft", "Action", "Recipes", "HelpButton"})));
    QVERIFY(!world.craft().diceActive());
    QVERIFY(!run->pressBind("ToggleCraft"));
    QVERIFY(clickIn(*run, childOf(row, "Item02"), Right));
    QVERIFY(world.alchemyActive());
    QVERIFY(clickIn(*run, childOf(row, "Item03"), Right));
    QVERIFY(world.alchemyBusy());
    QVERIFY(!run->evaluate(QStringLiteral("common.StateReloadManagedAddon('AlchemyV2')")));
    run->step(1);
    QVERIFY(run->pressBind("ToggleAlchemy"));
    QVERIFY(clickIn(*run, stockPath(*run, "AlchemyV2",
                                    {"MainFrame", "Alchemy", "Game", "Controls", "RecipeButton"})));
    QVERIFY(!world.alchemyActive());
    const auto herb = world.inventoryItem(QStringLiteral("Item_Herb"));
    QVERIFY(herb);
    QCOMPARE(world.items().find(*herb)->count, 2);
    QVERIFY(run->handlerErrors().empty());
}
