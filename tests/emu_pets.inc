void TestEmuStock::clientPetCommands() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    for (const auto* name : {"DRUID", "NECROMANCER"}) {
        const auto klass = QString::fromLatin1(name);
        const auto world = emu::WorldFixture::fromJson(emu::demoClassWorld(klass));
        QVERIFY(world);
        options.world = *world;
        const auto run = testsupport::startAddon(*m_addon, options, QStringLiteral(R"lua(
            Global("stateEvents", 0)
            Global("pointEvents", 0)
            Global("lastPet", -1)
            common.RegisterEventHandler(function() stateEvents = stateEvents + 1 end,
                "EVENT_ACTIVE_PET_STATE_CHANGED")
            common.RegisterEventHandler(function() pointEvents = pointEvents + 1 end,
                "EVENT_DRUID_PET_COMMAND_POINTS_CHANGED")
            common.RegisterEventHandler(function(e) lastPet = e.lastType end,
                "EVENT_ACTIVE_PET_EXIST_CHANGED")
        )lua"),
                                                 m_error);
        QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
        auto& host = *run->world();
        const auto avatar = host.roster().avatarId();
        const auto* pet = host.roster().activePetOf(avatar);
        QVERIFY(pet);
        const auto id = pet->id;
        const auto* addon = klass == u"DRUID" ? "ClassAddonDruid" : "ClassAddonNecromancer";
        const auto* panel = stockPath(*run, addon, {"PetPanel"});
        const auto* compact = childOf(panel, "ActionsMini");
        const auto* detailed = childOf(panel, "ActionsFull");
        const auto* portrait = stockPath(*run, addon, {"PetPanel", "PortraitFrame", "Portrait"});
        QVERIFY(panel && compact && detailed && portrait);
        QVERIFY(!run->evaluate(QStringLiteral(
            "options.SetOptionEnabled('option_swow_detailed_pet_commands', false, true)")));
        run->step(16);
        QVERIFY(run->layout().isShown(*compact) && !run->layout().isShown(*detailed));
        const auto* attack = childOf(childOf(compact, "Action01"), "Button");
        const auto* follow = childOf(childOf(compact, "Action02"), "Button");
        QVERIFY(attack && follow && host.targetSlot());
        QVERIFY(clickIn(*run, follow));
        QVERIFY(!pet->unit.inCombat);
        QVERIFY(!hoverIn(*run, attack).name.isEmpty());
        QVERIFY(clickIn(*run, attack));
        QVERIFY(pet->unit.inCombat);
        QCOMPARE(host.primaryTargetSlot(id), host.targetSlot());
        QVERIFY(run->pressBind("class_action_02"));
        QVERIFY(!host.primaryTargetSlot(id));
        QVERIFY(!run->evaluate(QStringLiteral(
            "options.SetOptionEnabled('option_swow_detailed_pet_commands', true, true)")));
        run->step(16);
        QVERIFY(!run->layout().isShown(*compact) && run->layout().isShown(*detailed));
        for (const auto* cell : {"Action03", "Action04", "Action05", "Action06"})
            QVERIFY(clickIn(*run, childOf(childOf(detailed, cell), "Button")));
        QVERIFY(!run->evaluate(QStringLiteral(R"lua(
            assert(avatar.GetPetMoveMode() == PET_MOVE_STAY)
            assert(avatar.GetPetAggroMode() == PET_AGGRO_AGGRESIVE)
            assert(stateEvents >= 5 and not avatar.IsPetInCombat())
            avatar.SetPetAggroMode(PET_AGGRO_PASSIVE)
            avatar.PetAttack()
            assert(avatar.IsPetInCombat())
        )lua")));
        QCOMPARE(host.currentPetAggro(), 2);
        const auto victim = host.spawn({.name = "Pet target", .player = false}, emu::Role::Mob);
        host.setTargetSlot(victim);
        QVERIFY(host.petCommand(0));
        host.setVitality(victim, emu::WorldHost::Vitality::Dead);
        QVERIFY(!pet->unit.inCombat && !host.primaryTargetSlot(id));
        QVERIFY(!host.canPetCommand(0));
        host.setVitality(victim, emu::WorldHost::Vitality::Alive);
        QVERIFY(host.petCommand(0));
        host.despawn(victim);
        QVERIFY(!pet->unit.inCombat && !host.primaryTargetSlot(id));
        if (klass == u"DRUID") {
            QVERIFY(host.setClassVariable(QStringLiteral("druidCommandPoints"), 0));
            QCOMPARE(host.petPoints(), 0);
            QVERIFY(host.changePetPoints(std::numeric_limits<int>::max()));
            QVERIFY(!host.changePetPoints(1));
            QVERIFY(!run->evaluate(QStringLiteral(R"lua(
                local p = avatar.GetDruidPetCommandPoints()
                assert(pointEvents == 2 and p.value == p.maxValue)
            )lua")));
        } else {
            const auto* pool = stockPath(*run, "Plates", {"Avatar", "NecromancerPool"});
            QVERIFY(pool && run->layout().isShown(*pool));
            host.setClassVariable(QStringLiteral("BloodPool"), 0);
            QVERIFY(!run->evaluate(
                QStringLiteral("assert(avatar.GetNecromancerBloodPool().value == 0)")));
        }
        QVERIFY(clickIn(*run, portrait));
        QCOMPARE(host.targetSlot(), std::optional{id});
        QVERIFY(!host.canPetCommand(0));
        host.setTargetSlot(std::nullopt);
        QVERIFY(!host.petCommand(0));
        host.setVitality(id, emu::WorldHost::Vitality::Dead);
        QVERIFY(!host.petCommand(1));
        host.despawn(id);
        run->step(16);
        QVERIFY(!run->layout().isShown(*panel));
        QVERIFY(!host.petCommand(1));
        QVERIFY(!run->evaluate(QStringLiteral(R"lua(
            assert(not avatar.GetDruidPetCommandPoints())
            assert(lastPet == PET_TYPE_DRUID or lastPet == PET_TYPE_NECROMANCER)
        )lua")));
        QVERIFY(run->handlerErrors().empty());
    }
}

void TestEmuStock::clientProcPanels() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    const auto world = emu::WorldFixture::fromJson(emu::demoClassWorld(QStringLiteral("WARLOCK")));
    QVERIFY(world);
    options.world = *world;
    options.world.avatar.buffs.clear();
    const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
    QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
    auto& host = *run->world();
    const auto avatar = host.roster().avatarId();
    const auto* slot = host.activePanel().action(0);
    QVERIFY(slot && slot->type == emu::ActionType::Spell);
    const auto* ready =
        stockPath(*run, "ContextActionbar", {"ActionBar", "Action01", "ProcsReady"});
    const auto* panel = stockPath(*run, "ProcsVisualization", {"PanelWARLOCK", "ProcsPanel03"});
    const auto* first = childOf(panel, "Part01");
    const auto* last = childOf(panel, "Part10");
    QVERIFY(ready && panel && first && last);
    QVERIFY(panel->TransparentInput.value_or(false) && last->TransparentInput.value_or(false));
    emu::FixtureBuff proc{.sysName = "Stack",
                          .stackCount = 1,
                          .durationMs = 4000,
                          .remainingMs = 500,
                          .groups = {"Proc_Panel03_Stack"},
                          .gainSpells = {host.settings().spells.at(slot->index).sysName}};
    const auto id = host.addBuff(avatar, proc);
    run->step(16);
    QVERIFY(!run->layout().isShown(*panel));
    proc.remainingMs = 4000;
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(16);
    QVERIFY(run->layout().isShown(*first) && run->layout().isShown(*ready));
    proc.stackCount = 15;
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(16);
    QVERIFY(run->layout().isShown(*last) && !run->layout().isShown(*first));
    QCOMPARE(stockLabel(*run, childOf(childOf(last, "Timer"), "Label")), QStringLiteral("4"));
    const auto rival = host.addBuff(avatar, {.sysName = "Rival",
                                             .stackCount = 8,
                                             .durationMs = 2000,
                                             .remainingMs = 2000,
                                             .groups = {"Proc_Panel03_NoStack"}});
    run->step(16);
    QVERIFY(run->layout().isShown(*first) && !run->layout().isShown(*last));
    host.removeBuff(avatar, rival);
    run->step(16);
    QVERIFY(!run->layout().isShown(*panel));
    proc.stackCount = 2;
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(16);
    QVERIFY(run->layout().isShown(*panel));
    QVERIFY(!run->evaluate(
        QStringLiteral("options.SetOptionEnabled('procs_visualization_show', false, true)")));
    run->step(16);
    QVERIFY(!run->layout().isShown(*panel) && !run->layout().isShown(*ready));
    QVERIFY(!run->evaluate(
        QStringLiteral("options.SetOptionEnabled('procs_visualization_show', true, true)")));
    run->step(16);
    const auto* second = childOf(panel, "Part02");
    QVERIFY(second && run->layout().isShown(*second));
    proc.remainingMs = 0;
    proc.durationMs = 0;
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(1);
    QVERIFY(!run->layout().isShown(*panel) && !run->layout().isShown(*ready));
    proc.durationMs = 4000;
    proc.remainingMs = 4000;
    QCOMPARE(host.addBuff(avatar, proc), id);
    proc.groups = {QStringLiteral("Proc_Panel04_NoStack")};
    proc.gainSpells.clear();
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(1);
    QVERIFY(!run->layout().isShown(*panel) && !run->layout().isShown(*ready));
    proc.groups = {QStringLiteral("Proc_Panel03_Stack")};
    QCOMPARE(host.addBuff(avatar, proc), id);
    run->step(3700);
    QVERIFY(second->fade && *second->fade > 0.0F && *second->fade < 1.0F);
    run->step(300);
    QVERIFY(!run->layout().isShown(*panel));
}
