// Hand-written, unlike its generated neighbours: each row is a JUDGEMENT that
// a constant answer is correct, with the reason it is. The suite holds every
// row against the live probe -- a name that stopped being a constant finding
// has an obsolete reason, and the row must go, not linger.
// Format: {qualified name, why the constant answer is right}.
{QStringLiteral("unit.GetZonePvPType"),
 QStringLiteral("факт зоны, а не юнита: все стоят в одной зоне")},
{QStringLiteral("unit.GetZonePvPDanger"),
 QStringLiteral("производное от того же факта зоны")},
{QStringLiteral("unit.GetFairyInfo"),
 QStringLiteral("базовая фикстура не задаёт полной карточки покровителя ни одному юниту")},
{QStringLiteral("unit.GetRitualActivePreset"),
 QStringLiteral("ни у одного юнита базовой фикстуры нет активного ритуального пресета")},
{QStringLiteral("unit.GetEquipmentItemIds"),
 QStringLiteral("чужая экипировка в модели не хранится; пусто для всех, кроме "
                "аватара, чей контейнер проба спрашивает не тем номером")},
{QStringLiteral("unit.GetEquipmentItemSlotUnlockedQualities"),
 QStringLiteral("анлоки качества слотов не в фикстуре; «всё открыто» — дефолт клиента")},
{QStringLiteral("avatar.GetSecretComponents"),
 QStringLiteral("нужен WorldSecretId; проба минтит только существ и предметы")},
{QStringLiteral("avatar.CanDisassembleItem"),
 QStringLiteral("карточка типизирует второй аргумент числом, и проба слушается "
                "карточки; вызов с двумя предметами различает (проверено пробой руками)")},
{QStringLiteral("avatar.GetMetaUpgradeCost"),
 QStringLiteral("цена читается со СТЕНДА мета-крафта, а стенд пуст, пока никто "
                "не разложил предметы; 0 — честная цена пустого стенда")},
{QStringLiteral("avatar.GetMetaUpgradeResults"),
 QStringLiteral("прогноз того же пустого стенда: canUpgrade=false, пока нечего улучшать")},
{QStringLiteral("itemLib.GetRequiredLevel"),
 QStringLiteral("предметы базовой фикстуры требуют 1-й уровень")},
{QStringLiteral("itemLib.IsGuildItem"),
 QStringLiteral("в базовой сумке нет гильдейских предметов")},
{QStringLiteral("itemLib.IsRitual"),
 QStringLiteral("в базовой сумке нет ритуальных предметов")},
{QStringLiteral("itemLib.IsNeedCheckPredicates"),
 QStringLiteral("предметы базовой сумки не требуют проверки предикатов")},
{QStringLiteral("itemLib.IsShowOnlyIconInLink"),
 QStringLiteral("предметы базовой сумки показывают полную ссылку")},
{QStringLiteral("avatar.IsItemsStackable"),
 QStringLiteral("оба аргумента получают один и тот же ID, объединение разных стопок проверяет av.stacks")},
{QStringLiteral("device.GetTransport"),
 QStringLiteral("все опрошенные устройства установлены на одном активном корабле")},
