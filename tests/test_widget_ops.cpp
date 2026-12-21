// Pure widget-graph ops (app/widget_ops.h): reparent/reorder index math and the
// reflective "copy properties" style transfer.
#include <memory>
#include <vector>

#include <QtTest/QtTest>

#include "app/widget_ops.h"
#include "model/ref.h"
#include "model/widget_placement.h"
#include "model/widget_types.h"

using namespace aoui;

namespace {

std::vector<model::XdbObject*> order(const model::Widget& p) {
    std::vector<model::XdbObject*> v;
    v.reserve(p.Children.size());
    for (const auto& r : p.Children)
        v.push_back(r.target);
    return v;
}

class TestWidgetOps : public QObject {
    Q_OBJECT

    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    template <typename T>
    T* keep(std::unique_ptr<T> p) {
        T* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }
    model::WidgetPanel* panel() { return keep(std::make_unique<model::WidgetPanel>()); }
    void attach(model::Widget* p, model::Widget* c) {
        p->Children.push_back(model::Ref<model::Widget>{.target = c, .href = {}});
    }

private slots:
    void init() { m_keep.clear(); }

    void reorderWithinParent() {
        auto* p = panel();
        auto *a = panel(), *b = panel(), *c = panel();
        attach(p, a);
        attach(p, b);
        attach(p, c); // [a,b,c]
        app::ops::reparentChild(*b, *p, *p, 0);
        QCOMPARE(order(*p), (std::vector<model::XdbObject*>{b, a, c}));
        app::ops::reparentChild(*b, *p, *p, 2); // move to slot 2 (pre-removal coords)
        QCOMPARE(order(*p), (std::vector<model::XdbObject*>{a, b, c}));
    }

    void reparentAcrossParents() {
        auto *p1 = panel(), *p2 = panel();
        auto *a = panel(), *x = panel();
        attach(p1, a);
        attach(p2, x);
        app::ops::reparentChild(*a, *p1, *p2, 1);
        QVERIFY(p1->Children.empty());
        QCOMPARE(order(*p2), (std::vector<model::XdbObject*>{x, a}));
    }

    void insertIndexIsClamped() {
        auto *p1 = panel(), *p2 = panel(), *a = panel();
        attach(p1, a);
        app::ops::reparentChild(*a, *p1, *p2, 99); // past the end -> appended
        QCOMPARE(order(*p2), (std::vector<model::XdbObject*>{a}));
    }

    void copyStyleSkipsIdentityAndChildren() {
        auto* src = keep(std::make_unique<model::WidgetButton>());
        src->Name = "Source";
        src->Priority = 7;
        src->Visible = false;
        src->Placement.X.Pos = 42.0f;
        attach(src, panel());

        auto* dst = keep(std::make_unique<model::WidgetPanel>());
        dst->Name = "Dest";
        auto* dstChild = panel();
        attach(dst, dstChild);

        app::ops::copyWidgetStyle(*src, *dst);

        // Style transferred...
        QCOMPARE(dst->Priority.value_or(-1), 7);
        QCOMPARE(dst->Visible.value_or(true), false);
        QCOMPARE_LT(qAbs(dst->Placement.X.Pos.value_or(0.0f) - 42.0f), 0.001f);
        // ...but identity and subtree left intact.
        QCOMPARE(QString::fromStdString(dst->Name), QStringLiteral("Dest"));
        QCOMPARE(order(*dst), (std::vector<model::XdbObject*>{dstChild}));
    }
};

} // namespace

QTEST_MAIN(TestWidgetOps)
#include "test_widget_ops.moc"
