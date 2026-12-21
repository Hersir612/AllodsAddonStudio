// MainForm footgun diagnosis + repair (app/form_fix.h): the insert-a-prototype
// helper that warns when the host form would hide or block its new child.
#include <memory>
#include <vector>

#include <QtTest/QtTest>

#include "app/form_fix.h"
#include "model/ref.h"
#include "model/widget.h"
#include "model/widget_align.h"
#include "model/widget_types.h"
#include "model/xdb_object.h"

using namespace aoui;

namespace {

class TestFormFix : public QObject {
    Q_OBJECT

    std::vector<std::unique_ptr<model::XdbObject>> m_keep;
    template <typename T>
    T* keep(std::unique_ptr<T> p) {
        T* raw = p.get();
        m_keep.push_back(std::move(p));
        return raw;
    }

    // A form + one button child, with the placement/flags left to the caller.
    model::WidgetForm* formWithButton() {
        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Name = "MainForm";
        auto* btn = keep(std::make_unique<model::WidgetButton>());
        btn->Name = "Btn";
        form->Children.push_back(model::Ref<model::Widget>{.target = btn, .href = {}});
        return form;
    }

private slots:
    void init() { m_keep.clear(); }

    void diagnosesEveryFootgun() {
        auto* form = formWithButton();
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW; // + no Size -> collapses
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        form->Visible = false;
        form->TransparentInput = true;
        // PickChildrenOnly unset.

        const app::FormFixes fx = app::diagnoseForm(*form);
        QVERIFY(fx.alignX);
        QVERIFY(fx.alignY);
        QVERIFY(fx.visible);
        QVERIFY(fx.input);
        QVERIFY(fx.pick);
        QVERIFY(fx.any());
    }

    void applyMakesFormClean() {
        auto* form = formWithButton();
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_LOW;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_HIGH;
        form->Visible = false;
        form->TransparentInput = true;

        app::applyFormFixes(*form, app::diagnoseForm(*form));

        // Re-diagnosing the repaired form finds nothing.
        QVERIFY(!app::diagnoseForm(*form).any());
        QCOMPARE(*form->Placement.X.Align, model::WidgetAlign::WIDGET_ALIGN_BOTH);
        QCOMPARE(*form->Placement.Y.Align, model::WidgetAlign::WIDGET_ALIGN_BOTH);
        QCOMPARE(*form->Visible, true);
        QCOMPARE(*form->TransparentInput, false);
        QCOMPARE(*form->PickChildrenOnly, true);
    }

    void correctFormIsQuiet() {
        auto* form = formWithButton();
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Visible = true;
        form->TransparentInput = false;
        form->PickChildrenOnly = true;
        QVERIFY(!app::diagnoseForm(*form).any());
    }

    void bothWithZeroSizeIsNotCollapsed() {
        // WIDGET_ALIGN_BOTH stretches to the parent; an explicit Size 0 is ignored,
        // so it must not be flagged (the scrollbar prototypes use exactly this).
        auto* form = formWithButton();
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.X.Size = 0.0f;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Visible = true;
        form->TransparentInput = false;
        form->PickChildrenOnly = true;
        const app::FormFixes fx = app::diagnoseForm(*form);
        QVERIFY(!fx.alignX);
        QVERIFY(!fx.alignY);
    }

    void inputFlagsIgnoredWithoutInteractiveChild() {
        // A form whose only child is a plain panel: TransparentInput/PickChildrenOnly
        // do not matter (nothing wants a click), so they are not flagged.
        auto* form = keep(std::make_unique<model::WidgetForm>());
        form->Placement.X.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Placement.Y.Align = model::WidgetAlign::WIDGET_ALIGN_BOTH;
        form->Visible = true;
        form->TransparentInput = true; // would be flagged if a button existed
        auto* panel = keep(std::make_unique<model::WidgetPanel>());
        form->Children.push_back(model::Ref<model::Widget>{.target = panel, .href = {}});
        const app::FormFixes fx = app::diagnoseForm(*form);
        QVERIFY(!fx.input);
        QVERIFY(!fx.pick);
        QVERIFY(!fx.any());
    }
};

} // namespace

QTEST_APPLESS_MAIN(TestFormFix)
#include "test_form_fix.moc"
