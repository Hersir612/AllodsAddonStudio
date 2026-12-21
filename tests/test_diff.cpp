// Reflective XDB diff (model/diff.h + model/graph_diff.h): build two
// in-memory addon graphs with known differences and assert every field- and
// object-level delta is reported (and identical graphs report nothing).
#include <memory>
#include <vector>

#include <QtTest/QtTest>

#include "model/ref.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"
#include "model/graph_diff.h"

using namespace aoui;

namespace {

const reflect::GraphDelta* find(const std::vector<reflect::GraphDelta>& v,
                                reflect::GraphDelta::Kind kind, const QString& field) {
    for (const auto& d : v)
        if (d.kind == kind && d.field == field)
            return &d;
    return nullptr;
}

int countKind(const std::vector<reflect::GraphDelta>& v, reflect::GraphDelta::Kind kind) {
    int n = 0;
    for (const auto& d : v)
        n += (d.kind == kind) ? 1 : 0;
    return n;
}

} // namespace

class TestDiff : public QObject {
    Q_OBJECT

    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    template <typename T>
    T* keep(std::unique_ptr<T> p) {
        T* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }
    void addChild(model::Widget* parent, model::Widget* child) {
        parent->Children.push_back(model::Ref<model::Widget>{child, {}});
    }

private slots:
    void init() { m_keep.clear(); }

    // A changed scalar, an added optional, a changed nested-optional and an
    // added / removed child object.
    void reportsFieldAndObjectDeltas() {
        auto* a = keep(std::make_unique<model::WidgetForm>());
        a->Name = "Root";
        auto* aChild = keep(std::make_unique<model::WidgetPanel>());
        aChild->Name = "A";
        addChild(a, aChild);

        auto* b = keep(std::make_unique<model::WidgetForm>());
        b->Name = "Root";
        b->Priority = 5;              // added optional scalar
        b->Placement.X.Pos = 10.0f;   // added nested-optional scalar
        auto* bChild = keep(std::make_unique<model::WidgetPanel>());
        bChild->Name = "A2";          // changed scalar on the matched child
        addChild(b, bChild);
        auto* bExtra = keep(std::make_unique<model::WidgetPanel>());
        bExtra->Name = "B";
        addChild(b, bExtra);          // an object present only on the B side

        const auto d = reflect::diffGraph(a, b);

        // Root-object field deltas.
        QVERIFY(find(d, reflect::GraphDelta::Kind::FieldAdded, QStringLiteral("Priority")));
        const auto* posAdd =
            find(d, reflect::GraphDelta::Kind::FieldAdded, QStringLiteral("Placement.X.Pos"));
        QVERIFY(posAdd);
        QCOMPARE(posAdd->after, QStringLiteral("10"));

        // Matched child scalar change.
        const auto* nameChg =
            find(d, reflect::GraphDelta::Kind::FieldChanged, QStringLiteral("Name"));
        QVERIFY(nameChg);
        QCOMPARE(nameChg->before, QStringLiteral("A"));
        QCOMPARE(nameChg->after, QStringLiteral("A2"));

        // The B-only child surfaces as an added object.
        QCOMPARE(countKind(d, reflect::GraphDelta::Kind::ObjectAdded), 1);
        QCOMPARE(countKind(d, reflect::GraphDelta::Kind::ObjectRemoved), 0);
    }

    void identicalGraphsHaveNoDeltas() {
        auto* a = keep(std::make_unique<model::WidgetForm>());
        a->Name = "Root";
        a->Priority = 3;
        auto* aChild = keep(std::make_unique<model::WidgetPanel>());
        aChild->Name = "Panel";
        addChild(a, aChild);

        auto* b = keep(std::make_unique<model::WidgetForm>());
        b->Name = "Root";
        b->Priority = 3;
        auto* bChild = keep(std::make_unique<model::WidgetPanel>());
        bChild->Name = "Panel";
        addChild(b, bChild);

        QVERIFY(reflect::diffGraph(a, b).empty());
    }

    // A matched edge whose concrete type changed is reported as a type change,
    // not as a field diff.
    void typeChangeReported() {
        auto* a = keep(std::make_unique<model::WidgetForm>());
        auto* aChild = keep(std::make_unique<model::WidgetPanel>());
        addChild(a, aChild);
        auto* b = keep(std::make_unique<model::WidgetForm>());
        auto* bChild = keep(std::make_unique<model::WidgetButton>());
        addChild(b, bChild);

        const auto d = reflect::diffGraph(a, b);
        QCOMPARE(countKind(d, reflect::GraphDelta::Kind::TypeChanged), 1);
    }
};

QTEST_MAIN(TestDiff)
#include "test_diff.moc"
