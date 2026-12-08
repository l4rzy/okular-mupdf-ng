// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "self_signed_dialog.hpp"

#include "dialog_utils.hpp"
#include "generator/config/tooltip.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

#include <KLocalizedString>

#include <utility>

namespace Mu::Generator {

namespace {

// Marks a mandatory field. The marker stays outside the translatable text so
// each locale can decide whether/how to indicate required fields.
QString requiredFieldLabel(const QString& label)
{
    return label + QStringLiteral(" *");
}

} // namespace

SelfSignedCertificateDialog::SelfSignedCertificateDialog(QString databasePath, QWidget* parent)
    : QDialog(parent)
    , m_nickname(new QLineEdit(this))
    , m_commonName(new QLineEdit(this))
    , m_organization(new QLineEdit(this))
    , m_organizationalUnit(new QLineEdit(this))
    , m_locality(new QLineEdit(this))
    , m_state(new QLineEdit(this))
    , m_country(new QLineEdit(this))
    , m_email(new QLineEdit(this))
    , m_signingKey(new QComboBox(this))
    , m_validFrom(new QDateTimeEdit(QDateTime::currentDateTime(), this))
    , m_validUntil(new QDateTimeEdit(QDateTime::currentDateTime().addYears(1), this))
    , m_trustForVerification(
          new QCheckBox(i18n("Trust this certificate for verifying signatures in this database"), this))
    , m_databasePath(std::move(databasePath))
{
    // Step 1: Collect the subject identity fields used to construct the cert.
    setWindowTitle(CertificateManager::dialogTitle(i18n("Create Self-Signed Certificate"), m_databasePath));

    auto* subjectGroup = new QGroupBox(i18n("Certificate identity"), this);
    auto* subjectForm = new QFormLayout(subjectGroup);
    subjectForm->addRow(requiredFieldLabel(i18n("Nickname:")), m_nickname);
    subjectForm->addRow(i18n("Email:"), m_email);
    subjectForm->addRow(requiredFieldLabel(i18n("Common Name:")), m_commonName);
    subjectForm->addRow(i18n("Organization:"), m_organization);
    subjectForm->addRow(i18n("Organizational Unit:"), m_organizationalUnit);
    subjectForm->addRow(i18n("Locality:"), m_locality);
    subjectForm->addRow(i18n("State or Province:"), m_state);
    subjectForm->addRow(i18n("Country (2 letters):"), m_country);
    for (auto* field :
         { m_nickname, m_email, m_commonName, m_organization, m_organizationalUnit, m_locality, m_state, m_country }) {
        field->setMaxLength(256);
        // Prevent uneven row compression from shrinking native input borders.
        field->setMinimumHeight(field->sizeHint().height());
    }
    m_nickname->setMaxLength(128);
    m_country->setMaxLength(2);
    // NSS expects an ISO-style two-letter country code when one is supplied.
    m_country->setValidator(
        new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[A-Za-z]{0,2}")), m_country));

    auto* validityGroup = new QGroupBox(i18n("Validity and key"), this);
    auto* validityForm = new QFormLayout(validityGroup);
    m_validFrom->setCalendarPopup(true);
    m_validUntil->setCalendarPopup(true);

    // Step 2: Present validity and key details in a compact, aligned form.
    const auto addValueRow = [validityForm, validityGroup](const QString& labelText, QWidget* value) {
        auto* row = new QWidget(validityGroup);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(10);

        rowLayout->addWidget(new QLabel(labelText, row));

        auto* line = new QFrame(row);
        line->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        line->setStyleSheet(QStringLiteral("border: none; border-bottom: 1px solid palette(midlight);"));
        line->setFrameShape(QFrame::HLine);
        line->setFrameShadow(QFrame::Plain);
        rowLayout->addWidget(line);
        rowLayout->addWidget(value);

        validityForm->addRow(row);
    };

    addValueRow(i18n("Valid from:"), m_validFrom);
    addValueRow(i18n("Valid until:"), m_validUntil);
    using Plugin::Crypto::CertificateDatabase::SigningKey;
    m_signingKey->setObjectName(QStringLiteral("signingKey"));
    m_signingKey->addItem(i18n("RSA 2048 (legacy)"), static_cast<int>(SigningKey::Rsa2048));
    m_signingKey->addItem(i18n("RSA 3072"), static_cast<int>(SigningKey::Rsa3072));
    m_signingKey->addItem(i18n("RSA 4096"), static_cast<int>(SigningKey::Rsa4096));
    m_signingKey->addItem(i18n("ECDSA P-256 (legacy)"), static_cast<int>(SigningKey::EcdsaP256));
    m_signingKey->addItem(i18n("ECDSA P-384"), static_cast<int>(SigningKey::EcdsaP384));
    // Default to a non-legacy key; RSA 3072 is the second item above.
    m_signingKey->setCurrentIndex(1);
    m_signingKey->setToolTip(Config::wrapToolTip(i18n("Choose the signing key for the new certificate.")));
    addValueRow(i18n("Signing key:"), m_signingKey);
    m_trustForVerification->setObjectName(QStringLiteral("trustForVerification"));
    validityForm->addRow(m_trustForVerification);
    auto* trustDescription = new QLabel(
        i18n("Also grants S/MIME trust in this NSS database. Other users must trust your certificate separately."),
        validityGroup);
    trustDescription->setWordWrap(true);
    validityForm->addRow(trustDescription);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(i18n("Create"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // Step 3: Accepting closes the dialog; the parent performs NSS generation.
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(subjectGroup);
    layout->addWidget(validityGroup);
    layout->addWidget(buttons);
    m_nickname->setFocus();
    resize(520, 460);
}

Plugin::Crypto::CertificateDatabase::SelfSignedCertificateOptions
SelfSignedCertificateDialog::certificateOptions() const
{
    // Preserve field order required by SelfSignedCertificateOptions; no NSS
    // operation is performed while the dialog is merely being inspected.
    return { m_nickname->text(),
             m_commonName->text(),
             m_organization->text(),
             m_organizationalUnit->text(),
             m_locality->text(),
             m_state->text(),
             m_country->text(),
             m_validFrom->dateTime(),
             m_validUntil->dateTime(),
             m_email->text(),
             static_cast<Plugin::Crypto::CertificateDatabase::SigningKey>(m_signingKey->currentData().toInt()),
             m_trustForVerification->isChecked() };
}

} // namespace Mu::Generator
