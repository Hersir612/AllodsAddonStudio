void TestEmuStock::clientCombatText() {
    const auto root = qEnvironmentVariable("AOUI_TEST_CLIENT_ROOT");
    if (root.isEmpty())
        QSKIP("Set AOUI_TEST_CLIENT_ROOT to test the installed client");
    emu::RunOptions options;
    options.stockUi = io::StockUiSource::Client;
    options.gameRoot = io::toPath(root);
    options.fixtureJson = QStringLiteral(R"json({
        "avatar":{"name":"Avatar","health":900,"maxHealth":1000,"mana":100,"maxMana":100,
                  "manaType":"MANA_TYPE_ENERGY","followers":[{"name":"Pet","health":100,"maxHealth":100}]},
        "target":{"name":"Target","health":1000,"maxHealth":1000,
                  "mana":100,"maxMana":100,"manaType":"MANA_TYPE_MANA"}
    })json");
    const auto fixture = emu::WorldFixture::fromJson(options.fixtureJson.toUtf8());
    QVERIFY(fixture);
    options.world = *fixture;
    const auto script = emu::CombatScript::fromJson(R"json({"steps":[
        {"atMs":50,"do":"points-announce","text":"old"},
        {"atMs":60,"do":"points-announce","text":"+5","repeat":{"times":20}},
        {"atMs":100,"do":"damage","source":"Pet","target":"target","amount":42,
         "critical":true,"revealSourceAfterMs":100},
        {"atMs":200,"do":"damage","source":"target","target":"avatar","amount":32},
        {"atMs":200,"do":"damage","source":"target","target":"Pet","amount":16}
    ]})json");
    QVERIFY(script);
    const auto lua = QStringLiteral(R"lua(
        Global("pointsCount", 0)
        Global("updates", 0)
        common.RegisterEventHandler(function(p)
            assert(p.objectId == avatar.GetId() and p.text and type(p.values) == "table")
            pointsCount = pointsCount + 1
        end, "EVENT_CLIENT_MESSAGE", {sysId = "ENUM_POINTS_ANNOUNCE"})
        common.RegisterEventHandler(function() end, "EVENT_UNIT_DAMAGE_RECEIVED")
        common.RegisterEventHandler(function() updates = updates + 1 end,
            "EVENT_UNIT_DAMAGE_RECEIVED_UPDATE")
    )lua");
    const auto run = testsupport::startAddon(*m_addon, options, lua, m_error);
    QVERIFY2(run, qPrintable(m_error));
    QVERIFY(run->playScenario(*script));
    run->step(550);
    constexpr auto damage = "ContextDamageVisualization";
    constexpr auto points = "ScrollingCombatText";
    const auto targetText = [=](AddonRuntime& runtime) {
        return stockPath(runtime, damage, {"TargetPanel", "EnemyDmgPanel00", "SlidePanel", "Text"});
    };
    const auto* target = targetText(*run);
    const auto* avatar =
        stockPath(*run, damage, {"AvatarPanel", "DmgPanel00", "SlidePanel", "Text"});
    const auto* pet =
        stockPath(*run, damage, {"AvatarPetPanel", "DmgPanel00", "SlidePanel", "Text"});
    const auto* item = stockPath(*run, points, {"Item19", "Text"});
    const auto* second = stockPath(*run, damage, {"TargetPanel", "EnemyDmgPanel01"});
    const auto* exp = stockPath(*run, damage, {"ExpPanel"});
    QVERIFY(target && avatar && pet && item && second && exp);
    for (const auto* widget : {target, avatar, pet, item}) {
        QVERIFY(run->layout().isShown(*widget));
        QVERIFY(widget->TransparentInput.value_or(false));
    }
    QVERIFY(!run->layout().isShown(*second));
    QVERIFY(!run->layout().isShown(*exp));
    QVERIFY(!stockPath(*run, points, {"Item20"}));
    QCOMPARE(stockLabel(*run, target), QStringLiteral("42"));
    QCOMPARE(stockLabel(*run, avatar), QStringLiteral("-32"));
    QCOMPARE(stockLabel(*run, pet), QStringLiteral("-16"));
    QCOMPARE(stockLabel(*run, item), QStringLiteral("+5"));
    QCOMPARE(run->binding().transforms().textScale(*target), 2.5F);
    QVERIFY(!run->evaluate(QStringLiteral("assert(pointsCount == 21 and updates == 1)")));
    const auto journal = emu::InputJournal::fromText(run->journal().toText());
    QVERIFY(journal);
    for (int i = 0; i < 2; ++i) {
        const auto other = testsupport::startAddon(*m_addon, options, lua, m_error);
        QVERIFY2(other, qPrintable(m_error));
        if (i == 0) {
            QVERIFY(other->playScenario(*script));
            for (int step = 0; step < 55; ++step)
                other->step(10);
        } else {
            other->replay(*journal);
        }
        const auto* value = targetText(*other);
        QVERIFY(value);
        QCOMPARE(other->binding().transforms().textScale(*value), 2.5F);
        QCOMPARE(stockLabel(*other, value), stockLabel(*run, target));
        const auto a = centreOf(*run, target);
        const auto b = centreOf(*other, value);
        QVERIFY(a && b);
        QCOMPARE(a->x, b->x);
        QCOMPARE(a->y, b->y);
        QVERIFY(other->handlerErrors().empty());
    }
    run->step(709);
    QVERIFY(run->layout().isShown(*item));
    run->step(1);
    QVERIFY(!run->layout().isShown(*item));
    run->step(1089);
    QVERIFY(run->layout().isShown(*target));
    QVERIFY(target->fade && *target->fade > 0.0F && *target->fade < 1.0F);
    run->step(1);
    QVERIFY(!run->layout().isShown(*target));

    auto& host = *run->world();
    const auto self = host.roster().avatarId();
    const auto* follower = host.roster().activePetOf(self);
    QVERIFY(follower && host.targetSlot());
    const auto petId = follower->id;
    const auto enemy = *host.targetSlot();
    host.damage(enemy, enemy, 5, {});
    host.heal(petId, enemy, 4, {});
    host.changeMana(enemy, enemy, -5);
    run->step(1);
    QVERIFY(!run->layout().isShown(*target));
    host.heal(self, enemy, 200, {});
    host.heal(self, enemy, 200, {});
    run->step(1);
    QCOMPARE(stockLabel(*run, target), QStringLiteral("43"));
    QVERIFY(!run->layout().isShown(*second));
    host.changeMana(self, enemy, -9);
    host.changeMana(enemy, self, -7);
    run->step(1);
    QCOMPARE(stockLabel(*run, target), QStringLiteral("-9"));
    QCOMPARE(stockLabel(*run, avatar), QStringLiteral("-7"));

    host.setTargetSlot(petId);
    host.damage(enemy, petId, 17, {});
    run->step(1);
    QCOMPARE(stockLabel(*run, pet), QStringLiteral("-17"));
    QVERIFY(!run->layout().isShown(*target));
    host.despawn(petId);
    host.setTargetSlot(enemy);
    for (int amount = 1; amount <= 6; ++amount)
        host.damage(self, enemy, amount, {});
    run->step(1);
    QVERIFY(!run->layout().isShown(*pet));
    QCOMPARE(stockLabel(*run, target), QStringLiteral("6"));
    QCOMPARE(stockLabel(*run, stockPath(*run, damage,
                                        {"TargetPanel", "EnemyDmgPanel04", "SlidePanel", "Text"})),
             QStringLiteral("2"));

    QVERIFY(!run->evaluate(
        QStringLiteral("common.StateUnloadManagedAddon('ContextDamageVisualization')")));
    QVERIFY(run->playScenario(*script));
    run->step(550);
    QVERIFY(!run->binding().registry().alive(*target));
    QVERIFY(run->layout().isShown(*item));
    QVERIFY(!run->evaluate(QStringLiteral(R"lua(
        common.StateLoadManagedAddon("ContextDamageVisualization")
        common.StateReloadManagedAddon("ContextDamageVisualization")
        common.StateUnloadManagedAddon("ScrollingCombatText")
    )lua")));
    host.damage(enemy, self, 1000, {});
    run->step(150);
    QVERIFY(!run->binding().registry().alive(*item));
    const auto* lethal =
        stockPath(*run, damage, {"AvatarPanel", "DmgPanel00", "SlidePanel", "Text"});
    QVERIFY(lethal && run->layout().isShown(*lethal));
    QCOMPARE(stockLabel(*run, lethal), QStringLiteral("-1000"));
    QVERIFY(run->handlerErrors().empty());
}
