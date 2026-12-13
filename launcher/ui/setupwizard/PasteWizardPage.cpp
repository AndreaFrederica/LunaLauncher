#include "PasteWizardPage.h"
#include "ui_PasteWizardPage.h"

#include "Application.h"
#include "settings/SettingsObject.h"
#include "net/PasteUpload.h"

PasteWizardPage::PasteWizardPage(QWidget* parent) : BaseWizardPage(parent), ui(new Ui::PasteWizardPage)
{
    ui->setupUi(this);
}

PasteWizardPage::~PasteWizardPage()
{
    delete ui;
}

void PasteWizardPage::initializePage() {}

bool PasteWizardPage::validatePage()
{
    auto s = APPLICATION->settings();
    QString prevPasteURL = s->get("PastebinURL").toString();
    s->reset("PastebinURL");
    if (ui->previousSettingsRadioButton->isChecked()) {
        const PasteUpload::Type nullPointer(PasteUpload::Type::NullPointer);
        s->set("PastebinType", nullPointer.toInt());
        if (prevPasteURL != nullPointer.defaultBase()) {
            s->set("PastebinCustomAPIBase", prevPasteURL);
        }
    }

    return true;
}

void PasteWizardPage::retranslate()
{
    ui->retranslateUi(this);
}
