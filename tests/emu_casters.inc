void TestEmuStock::clientCasters() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    const auto source = io::ClientInterface::open(io::toPath(root));
    QVERIFY(source);
    for (const auto* klass : {"MAGE", "BARD", "PRIEST", "ENGINEER", "PSIONIC", "WARLOCK"}) {
        const auto name = QString::fromLatin1(klass);
        emu::RunOptions options;
        options.gameRoot = io::toPath(root);
        options.stockUi = io::StockUiSource::Client;
        const auto json = emu::demoClassWorld(name);
        const auto world = emu::WorldFixture::fromJson(json);
        QVERIFY(world);
        options.world = *world;
        options.fixtureJson = QString::fromUtf8(json);
        const auto run = testsupport::startAddon(*m_addon, options, {}, m_error);
        QVERIFY2(run && run->hasClientHud(), qPrintable(m_error));
        run->step(16);
        auto& host = *run->world();
        const auto shown = [&](const model::Widget* widget) {
            return widget && run->layout().isShown(*widget);
        };
        const auto set = [&](const char* alias, int value) {
            host.setClassVariable(QString::fromLatin1(alias), value);
            run->step(16);
        };
        const auto press = [&](int slot) {
            run->pressKeyStroke(QStringLiteral("Shift+%1").arg(slot), {},
                                emu::InputEntry::KeyRepeat::First);
        };
        const auto* avatar = stockPath(*run, "Plates", {"Avatar"});
        QVERIFY(avatar);
        QVERIFY(!shown(stockPath(*run, "Plates", {"FanaticismItem"})));
        QVERIFY(!shown(stockPath(*run, "Plates", {"DissonanceItem"})));
        const auto* notes = childOf(avatar, "BardDissonance");
        const auto* faith = childOf(avatar, "PriestVars");
        QCOMPARE(shown(notes), name == u"BARD");
        QCOMPARE(shown(faith), name == u"PRIEST");
        QCOMPARE(shown(childOf(avatar, "PsionicStress")), name == u"PSIONIC");
        QCOMPARE(shown(childOf(childOf(avatar, "Bars"), "WarlockRage")), name == u"WARLOCK");
        if (name == u"MAGE") {
            const auto* main = stockPath(*run, "ClassAddonMage", {"MainPanel"});
            for (const auto* group : {"Fire", "Ice", "Lightning"}) {
                const auto* orb = childOf(childOf(main, group), "Orb");
                QVERIFY(shown(orb));
                QVERIFY(run->textureHook()(*orb).value_or(nullptr));
            }
            const auto* fire = childOf(main, "Fire");
            set("MageFireInstability", 10);
            QVERIFY(shown(childOf(fire, "Glow")));
            QCOMPARE(stockLabel(*run, childOf(fire, "Value")), QStringLiteral("3"));
            set("MageFireInstability", 0);
            QVERIFY(!shown(childOf(fire, "Glow")));
            const auto* empty = (*source)->relatedTexture("ClassAddonMage", "ForceState0", "Fire");
            QVERIFY(empty);
            QCOMPARE(run->textureHook()(*childOf(fire, "Orb")).value_or(nullptr), empty);
        } else if (name == u"BARD") {
            const auto* last = childOf(notes, "DissonanceItem07");
            set("Drive", 6);
            QVERIFY(shown(childOf(last, "NoteEmpty")));
            QVERIFY(!shown(childOf(last, "Note")));
            set("Drive", 7);
            QVERIFY(shown(childOf(last, "Note")));
            QVERIFY(!shown(childOf(last, "NoteEmpty")));
        } else if (name == u"PRIEST") {
            set("PriestFaith", 0);
            set("PriestZeal", 2);
            const auto* first = childOf(childOf(faith, "FanaticismPanel"), "FanaticismItem01");
            const auto* clip = childOf(first, "EmptyClip");
            QVERIFY(shown(clip));
            QVERIFY(hasStockImage(childOf(clip, "FanaticismEmpty")));
            QVERIFY(hasStockImage(childOf(first, "FanaticismFill")));
            QCOMPARE(clip->Placement.Y.Size.value_or(0.0F), 12.0F);
            QVERIFY(shown(childOf(first, "FanaticismFill")));
            set("PriestFaith", 1);
            QVERIFY(!shown(clip));
            QVERIFY(shown(childOf(first, "Flare")));
            run->step(400);
            QVERIFY(!shown(childOf(first, "Flare")));
        } else if (name == u"ENGINEER") {
            const auto* main = stockPath(*run, "ClassAddonEngineer", {"MainPanel"});
            const auto* arrow = childOf(main, "Arrow");
            QVERIFY(shown(arrow));
            set("EngineerOverheating", -201);
            QVERIFY(shown(childOf(main, "IndicatorIce")));
            QVERIFY(run->binding().transforms().rotation(*arrow) > 3.0F);
            set("EngineerOverheating", 200);
            QVERIFY(shown(childOf(main, "IndicatorFlame")));
            QCOMPARE(run->binding().transforms().rotation(*arrow), 0.0F);
            const auto* cell = childOf(childOf(main, "EngineerCommands"), "Spell01");
            QVERIFY(!hoverIn(*run, cell).name.isEmpty());
            QVERIFY(clickIn(*run, cell));
            const auto& commands = host.settings().engineerPetCommands;
            QCOMPARE(commands.size(), 3);
            QCOMPARE(host.casting().casting, commands.at(0));
            run->step(100);
            const auto* countdown = childOf(childOf(cell, "Frame"), "Countdown");
            QVERIFY(shown(countdown));
            QCOMPARE(stockLabel(*run, countdown), QStringLiteral("3"));
            press(1);
            QVERIFY(host.casting().casting.isEmpty());
            press(2);
            QCOMPARE(host.casting().casting, commands.at(1));
            run->step(100);
            const auto target = host.targetSlot();
            host.setTargetSlot(std::nullopt);
            press(3);
            QVERIFY(host.casting().casting.isEmpty());
            host.setTargetSlot(target);
            press(3);
            QCOMPARE(host.casting().casting, commands.at(2));
            run->step(3000);
            QVERIFY(!shown(countdown));
        } else if (name == u"PSIONIC") {
            const auto* main = stockPath(*run, "ClassAddonPsionic", {"MainPanel"});
            const auto* psi = childOf(main, "PsiPanel");
            QVERIFY(shown(psi));
            QVERIFY(!stockLabel(*run, childOf(psi, "Contact")).isEmpty());
            QVERIFY(clickIn(*run, childOf(psi, "Button")));
            QVERIFY(host.targetSlot());
            const auto* orders = childOf(main, "SpellsPanel");
            QVERIFY(shown(childOf(orders, "Spell01")));
            QVERIFY(shown(childOf(orders, "Spell02")));
            const auto& commands = host.settings().psionicOrders;
            QCOMPARE(commands.size(), 2);
            QVERIFY(clickIn(*run, childOf(orders, "Spell01")));
            QCOMPARE(host.casting().casting, commands.at(0));
            run->step(100);
            press(2);
            QCOMPARE(host.casting().casting, commands.at(1));
            host.setContact(QStringLiteral("PSIONIC_CONTACT_CRUDE"), {}, 0);
            const auto* target = host.roster().find(*host.targetSlot());
            QVERIFY(target);
            host.setContact(QStringLiteral("PSIONIC_CONTACT_NORMAL"), target->unit.name, 50);
            run->step(49);
            QVERIFY(shown(psi));
            run->step(1);
            QVERIFY(!shown(psi));
        } else {
            const auto* stance = stockPath(*run, "ClassAddonWarlock", {"Stance"});
            const auto* rune = childOf(stance, "Rune");
            QVERIFY(shown(rune));
            const auto* first = childOf(stance, "Spell01");
            QVERIFY(clickIn(*run, first));
            run->step(100);
            QCOMPARE(host.avatar().characterForm, QStringLiteral("Incubus"));
            const auto* incubus = (*source)->relatedTexture("ClassAddonWarlock", "Incubus");
            QVERIFY(incubus);
            QCOMPARE(run->textureHook()(*rune).value_or(nullptr), incubus);
            QVERIFY(shown(childOf(first, "Blink")));
            press(2);
            QCOMPARE(host.avatar().characterForm, QStringLiteral("TankDemon"));
            press(1); // The first stance is still on cooldown.
            QCOMPARE(host.avatar().characterForm, QStringLiteral("TankDemon"));
            run->step(100);
            press(3);
            QCOMPARE(host.avatar().characterForm, QStringLiteral("AstralHound"));
            run->step(100);
            press(4);
            run->step(100);
            QCOMPARE(host.avatar().characterForm, QStringLiteral("HumanForm"));
            QVERIFY(!shown(childOf(first, "Blink")));
            QVERIFY(shown(childOf(childOf(stance, "Spell04"), "Blink")));
        }
    }
}
