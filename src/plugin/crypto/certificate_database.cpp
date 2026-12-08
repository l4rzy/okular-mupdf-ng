// SPDX-FileCopyrightText: 2026 l4rzy <me@23ro.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "plugin/crypto/certificate_database.hpp"

#pragma push_macro("slots")
#undef slots
#include <cert.h>
#include <certdb.h>
#include <cryptohi.h>
#include <keyhi.h>
#include <p12.h>
#include <pk11pub.h>
#include <prerror.h>
#include <secasn1.h>
#include <secder.h>
#include <secerr.h>
#include <secoid.h>
#include <secport.h>
#pragma pop_macro("slots")

#include <QCryptographicHash>
#include <QDateTime>
#include <QRandomGenerator>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

#include "plugin/crypto/nss.hpp"
#include "plugin/crypto/nss_handles.hpp"
#include <paperbox/logging.hpp>

namespace Mu::Plugin::Crypto::CertificateDatabase {

namespace {

PRBool
pkcs12UnicodeAsciiConversion(PRBool, unsigned char*, unsigned int, unsigned char*, unsigned int, unsigned int*, PRBool);

// RAII guard for NSS process-global UCS-2 / ASCII conversion function.
// Note: NSS does not provide an API to query the previous conversion function pointer.
// The guard serializes exclusive process-wide access via paperbox::nss::nssMutex().
class Pkcs12ConversionGuard {
public:
    explicit Pkcs12ConversionGuard(std::mutex& mutex)
        : m_lock(mutex)
    {
        PORT_SetUCS2_ASCIIConversionFunction(pkcs12UnicodeAsciiConversion);
    }

    ~Pkcs12ConversionGuard() { PORT_SetUCS2_ASCIIConversionFunction(PORT_UCS2_ASCIIConversion); }

    Pkcs12ConversionGuard(const Pkcs12ConversionGuard&) = delete;
    Pkcs12ConversionGuard& operator=(const Pkcs12ConversionGuard&) = delete;

private:
    std::lock_guard<std::mutex> m_lock;
};

using SensitiveBytes = Plugin::Crypto::SensitiveBytes;

// =============================================================================
// Database Access & Error Reporting
// =============================================================================

void setError(QString* error, const QString& message)
{
    if (error)
        *error = message;
}

void clearError(QString* error)
{
    if (error)
        error->clear();
}

enum class DatabaseAccess {
    ReadOnly,
    ReadWrite,
};

bool ensureCertificateDatabase(const QString& databasePath, DatabaseAccess access, QString* error)
{
    const auto requestedMode = Plugin::Crypto::initializeNss(databasePath);
    if (requestedMode == Plugin::Crypto::NssRuntimeMode::ReadWrite)
        return true;
    if (requestedMode == Plugin::Crypto::NssRuntimeMode::ReadOnly) {
        if (access == DatabaseAccess::ReadOnly)
            return true;
        setError(error, QStringLiteral("The active NSS certificate database is read-only"));
        return false;
    }

    const auto activeMode = Plugin::Crypto::activeNssMode();
    if (activeMode == Plugin::Crypto::NssRuntimeMode::ReadOnly
        || activeMode == Plugin::Crypto::NssRuntimeMode::ReadWrite)
        setError(error, QStringLiteral("The selected NSS database is not active; restart Okular after changing it"));
    else
        setError(error, QStringLiteral("A persistent NSS certificate database is unavailable"));
    return false;
}

QString nssError()
{
    return QString::fromStdString(paperbox::nss::nssErrorMessage(PR_GetError()));
}

QString nssError(PRErrorCode error)
{
    return QString::fromStdString(paperbox::nss::nssErrorMessage(error));
}

// =============================================================================
// Certificate Time & Subject Encoding
// =============================================================================

bool convertToNssTime(const QDateTime& dateTime, PRTime* result)
{
    // NSS stores time in microseconds, so validate the millisecond conversion
    // before multiplying to avoid signed overflow.
    if (!result || !dateTime.isValid())
        return false;
    const qint64 milliseconds = dateTime.toMSecsSinceEpoch();
    if (milliseconds > std::numeric_limits<qint64>::max() / 1000
        || milliseconds < std::numeric_limits<qint64>::min() / 1000)
        return false;
    *result = milliseconds * 1000;
    return true;
}

std::optional<QString> escapeDnValue(const QString& value)
{
    // Use NSS's RFC 1485 escaping so commas, quotes, and control characters
    // cannot change the structure of the generated distinguished name.
    const QByteArray source = value.toUtf8();
    if (source.size() > (std::numeric_limits<int>::max() - 3) / 4)
        return std::nullopt;
    QByteArray escaped(source.size() * 4 + 3, '\0');
    if (CERT_RFC1485_EscapeAndQuote(escaped.data(),
                                    static_cast<int>(escaped.size()),
                                    const_cast<char*>(source.constData()),
                                    static_cast<int>(source.size()))
        != SECSuccess)
        return std::nullopt;
    return QString::fromUtf8(escaped.constData());
}

// =============================================================================
// PKCS#12 Password & Nickname Conversion
// =============================================================================

QByteArray encodePkcs12Password(const QString& password)
{
    // SEC_PKCS12DecoderStart expects the password in the BMP/UCS-2 form used
    // by the PKCS#12 PBE algorithms: big-endian UTF-16 code units followed by
    // a two-byte terminator.  The decoder does not perform this conversion for
    // those algorithms itself.
    QByteArray encoded;
    encoded.reserve((password.size() + 1) * 2);
    for (const QChar character : password) {
        const ushort value = character.unicode();
        encoded.append(static_cast<char>(value >> 8));
        encoded.append(static_cast<char>(value & 0xff));
    }
    encoded.append('\0');
    encoded.append('\0');
    return encoded;
}

SECItem* pkcs12NicknameCollision(SECItem* oldNickname, PRBool* cancel, void* argument)
{
    // PKCS#12 import invokes this callback for duplicate nicknames; cancel the
    // import instead of silently replacing an existing signing identity.
    auto setCancel = [&](PRBool value) {
        if (cancel)
            *cancel = value;
    };
    setCancel(PR_FALSE);

    auto* certificate = static_cast<CERTCertificate*>(argument);
    if (!certificate) {
        setCancel(PR_TRUE);
        return nullptr;
    }

    char* nickname = CERT_MakeCANickname(certificate);
    if (!nickname) {
        setCancel(PR_TRUE);
        return nullptr;
    }
    const size_t nicknameLength = std::strlen(nickname);
    if (nicknameLength > std::numeric_limits<unsigned int>::max()) {
        PORT_Free(nickname);
        setCancel(PR_TRUE);
        return nullptr;
    }
    if (oldNickname && oldNickname->data && oldNickname->len == nicknameLength
        && std::memcmp(oldNickname->data, nickname, nicknameLength) == 0) {
        PORT_Free(nickname);
        PORT_SetError(SEC_ERROR_IO);
        setCancel(PR_TRUE);
        return nullptr;
    }

    SECItem* replacement = PORT_ZNew(SECItem);
    if (!replacement) {
        PORT_Free(nickname);
        setCancel(PR_TRUE);
        return nullptr;
    }
    replacement->type = siAsciiString;
    replacement->data = reinterpret_cast<unsigned char*>(nickname);
    replacement->len = static_cast<unsigned int>(nicknameLength);
    return replacement;
}

PRBool pkcs12UnicodeAsciiConversion(PRBool,
                                    unsigned char* input,
                                    unsigned int inputLength,
                                    unsigned char* output,
                                    unsigned int outputCapacity,
                                    unsigned int* outputLength,
                                    PRBool)
{
    // PKCS#12 receives pre-encoded password bytes, so preserve them rather
    // than applying NSS's default character conversion a second time.
    if (!input || !output || !outputLength || outputCapacity < inputLength)
        return PR_FALSE;
    std::memcpy(output, input, inputLength);
    *outputLength = inputLength;
    return PR_TRUE;
}

using SlotHandle = paperbox::nss::NssSlot;
using CertificateHandle = paperbox::nss::NssCertificate;
using PrivateKeyHandle = paperbox::nss::NssPrivateKey;
using PublicKeyHandle = paperbox::nss::NssPublicKey;
using DecoderHandle = paperbox::nss::NssPkcs12Decoder;

using ArenaHandle = paperbox::nss::NssArena;

// =============================================================================
// Certificate Identity, Lookup & Decoding
// =============================================================================

QByteArray certificateFingerprint(const CERTCertificate* certificate)
{
    if (!certificate || !certificate->derCert.data || certificate->derCert.len == 0
        || static_cast<quint64>(certificate->derCert.len) > static_cast<quint64>(std::numeric_limits<int>::max()))
        return { };
    return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(certificate->derCert.data),
                                               static_cast<int>(certificate->derCert.len)),
                                    QCryptographicHash::Sha256);
}

CertificateIdentity certificateIdentity(PK11SlotInfo* slot, const CERTCertificate* certificate)
{
    return { static_cast<quint64>(PK11_GetModuleID(slot)),
             static_cast<quint64>(PK11_GetSlotID(slot)),
             certificateFingerprint(certificate) };
}

bool matchesSlot(const CertificateIdentity& identity, PK11SlotInfo* slot)
{
    return slot && identity.sha256Fingerprint.size() == QCryptographicHash::hashLength(QCryptographicHash::Sha256)
        && identity.moduleId == static_cast<quint64>(PK11_GetModuleID(slot))
        && identity.slotId == static_cast<quint64>(PK11_GetSlotID(slot));
}

CertificateHandle findCertificateInSlot(PK11SlotInfo* slot, const QByteArray& fingerprint)
{
    if (!slot || fingerprint.size() != QCryptographicHash::hashLength(QCryptographicHash::Sha256))
        return nullptr;
    paperbox::nss::NssCertificateList certificates(PK11_ListCertsInSlot(slot));
    if (!certificates)
        return nullptr;
    for (CERTCertListNode* node = CERT_LIST_HEAD(certificates.get()); !CERT_LIST_END(node, certificates.get());
         node = CERT_LIST_NEXT(node)) {
        if (node->cert && certificateFingerprint(node->cert) == fingerprint)
            return CertificateHandle(CERT_DupCertificate(node->cert));
    }
    return nullptr;
}

CertificateHandle decodeSignerCertificate(const QByteArray& data, QString* error)
{
    if (data.isEmpty() || data.size() > MaxSignerCertificateBytes) {
        setError(error, QStringLiteral("The certificate data is empty or exceeds the 1 MiB limit"));
        return nullptr;
    }
    QByteArray der = data;
    const QByteArray trimmed = data.trimmed();
    const QByteArray begin("-----BEGIN CERTIFICATE-----");
    const QByteArray end("-----END CERTIFICATE-----");
    if (trimmed.startsWith(begin)) {
        if (!trimmed.endsWith(end) || trimmed.count(begin) != 1 || trimmed.count(end) != 1) {
            setError(error, QStringLiteral("Exactly one PEM or DER certificate is required"));
            return nullptr;
        }
        QByteArray encoded = trimmed.mid(begin.size(), trimmed.size() - begin.size() - end.size());
        for (const char whitespace : { ' ', '\t', '\r', '\n' })
            encoded.replace(QByteArray(1, whitespace), QByteArray());
        const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.isEmpty()) {
            setError(error, QStringLiteral("The certificate data is invalid"));
            return nullptr;
        }
        der = decoded.decoded;
    }
    SECItem item { siBuffer, reinterpret_cast<unsigned char*>(der.data()), static_cast<unsigned int>(der.size()) };
    ArenaHandle arena(PORT_NewArena(DER_DEFAULT_CHUNKSIZE));
    SECItem outer { };
    // QuickDER's ANY template retains the complete encoded item. Require it to
    // consume all input; deprecated DER_Lengths fails unconditionally in newer NSS.
    if (!arena || der.isEmpty() || static_cast<unsigned char>(der.front()) != 0x30
        || SEC_QuickDERDecodeItem(arena.get(), &outer, SEC_AnyTemplate, &item) != SECSuccess || outer.len != item.len) {
        setError(error, QStringLiteral("Exactly one PEM or DER certificate is required"));
        return nullptr;
    }
    CertificateHandle certificate(CERT_NewTempCertificate(CERT_GetDefaultCertDB(), &item, nullptr, PR_FALSE, PR_TRUE));
    if (!certificate) {
        setError(error, QStringLiteral("The certificate data is invalid"));
        return nullptr;
    }
    if (CERT_IsCACert(certificate.get(), nullptr)) {
        setError(error, QStringLiteral("CA certificates cannot be added as individual trusted PDF signers"));
        return nullptr;
    }
    return certificate;
}

QSet<QByteArray> certificateFingerprintsInSlot(PK11SlotInfo* slot)
{
    QSet<QByteArray> fingerprints;
    if (!slot)
        return fingerprints;
    paperbox::nss::NssCertificateList certificates(PK11_ListCertsInSlot(slot));
    if (!certificates)
        return fingerprints;
    for (CERTCertListNode* node = CERT_LIST_HEAD(certificates.get()); !CERT_LIST_END(node, certificates.get());
         node = CERT_LIST_NEXT(node)) {
        const QByteArray fingerprint = certificateFingerprint(node->cert);
        if (!fingerprint.isEmpty())
            fingerprints.insert(fingerprint);
    }
    return fingerprints;
}

// =============================================================================
// Certificate & Key Rollback
// =============================================================================

SECStatus deleteCertificateInSlot(PK11SlotInfo* slot, CERTCertificate* certificate)
{
    if (!slot || !certificate)
        return SECFailure;
    PrivateKeyHandle privateKey(PK11_FindPrivateKeyFromCert(slot, certificate, nullptr));
    if (!privateKey)
        return SEC_DeletePermCertificate(certificate);
    return PK11_DeleteTokenCertAndKey(certificate, nullptr);
}

// Attempts key cleanup after a failed import and returns a suffix describing
// key material that could not be removed. Consumes both handles because the
// PKCS #11 delete calls also destroy the key objects.
QString keyRollbackSuffix(PrivateKeyHandle priv, PublicKeyHandle pub)
{
    if (paperbox::nss::deleteTokenKeypair(std::move(priv), std::move(pub)))
        return { };
    paperbox::log::write(paperbox::log::Level::Warning,
                         "Mu::Plugin",
                         std::string("Could not remove generated NSS key material: ") + nssError().toStdString());
    return QStringLiteral(" The generated key material could not be removed: %1").arg(nssError());
}

// =============================================================================
// Signer Trust Helpers
// =============================================================================

SECStatus grantSignerTrust(CERTCertificate* certificate, CERTCertTrust trust)
{
    trust.emailFlags |= CERTDB_TRUSTED | CERTDB_TERMINAL_RECORD;
    return CERT_ChangeCertTrust(CERT_GetDefaultCertDB(), certificate, &trust);
}

// =============================================================================
// Self-Signed Certificate Construction
// =============================================================================

bool checkSelfSignedOptions(const SelfSignedCertificateOptions& options,
                            QString* nickname,
                            QString* commonName,
                            QString* country,
                            PRTime* validFrom,
                            PRTime* validUntil,
                            QString* error)
{
    // Validate all user-controlled subject fields and dates before allocating
    // NSS objects or creating persistent key material.
    *nickname = options.nickname.trimmed();
    *commonName = options.commonName.trimmed();
    *country = options.country.trimmed();
    switch (options.signingKey) {
    case SigningKey::Rsa2048:
    case SigningKey::Rsa3072:
    case SigningKey::Rsa4096:
    case SigningKey::EcdsaP256:
    case SigningKey::EcdsaP384:
        break;
    default:
        setError(error, QStringLiteral("The signing key type is unsupported"));
        return false;
    }
    const QString email = options.email.trimmed();
    const QList<QString> subjectValues { *nickname,
                                         *commonName,
                                         options.organization.trimmed(),
                                         options.organizationalUnit.trimmed(),
                                         options.locality.trimmed(),
                                         options.state.trimmed(),
                                         *country,
                                         email };
    if (nickname->isEmpty() || commonName->isEmpty()) {
        setError(error, QStringLiteral("A nickname and Common Name are required"));
        return false;
    }
    if (std::any_of(
            subjectValues.cbegin(), subjectValues.cend(), [](const QString& value) { return value.size() > 256; })) {
        setError(error, QStringLiteral("Certificate fields must be 256 characters or shorter"));
        return false;
    }
    if (nickname->size() > 128) {
        setError(error, QStringLiteral("The certificate nickname must be 128 characters or shorter"));
        return false;
    }
    if (!email.isEmpty()) {
        const qsizetype at = email.indexOf(QLatin1Char('@'));
        if (at <= 0 || at != email.lastIndexOf(QLatin1Char('@')) || at == email.size() - 1
            || std::any_of(email.cbegin(), email.cend(), [](QChar character) { return character.isSpace(); })) {
            setError(error, QStringLiteral("The email address is invalid"));
            return false;
        }
    }
    if (!convertToNssTime(options.validFrom, validFrom) || !convertToNssTime(options.validUntil, validUntil)
        || options.validUntil <= options.validFrom) {
        setError(error, QStringLiteral("The certificate expiration must be after its start date"));
        return false;
    }
    if (!country->isEmpty()
        && (country->size() != 2 || !std::all_of(country->cbegin(), country->cend(), [](QChar character) {
                return character.unicode() < 128 && character.isLetter();
            }))) {
        setError(error, QStringLiteral("The country code must contain exactly two characters"));
        return false;
    }
    return true;
}

QByteArray buildDistinguishedNameBytes(const SelfSignedCertificateOptions& options,
                                       const QString& commonName,
                                       const QString& country,
                                       bool* validSubject)
{
    // Build the subject from escaped components so user text cannot inject
    // additional distinguished-name attributes.
    auto escapedOrInvalid = [&](const QString& rawValue) -> std::optional<QString> {
        const auto escaped = escapeDnValue(rawValue);
        if (!escaped)
            *validSubject = false;
        return escaped;
    };
    auto appendDn = [&](QStringList* dn, const QString& prefix, const QString& rawValue) {
        const QString value = rawValue.trimmed();
        if (value.isEmpty())
            return;
        if (auto escaped = escapedOrInvalid(value))
            dn->append(prefix + *escaped);
    };

    auto cn = escapedOrInvalid(commonName);
    if (!cn)
        return { };
    QStringList distinguishedName { QStringLiteral("CN=%1").arg(*cn) };
    appendDn(&distinguishedName, QStringLiteral("O="), options.organization);
    appendDn(&distinguishedName, QStringLiteral("OU="), options.organizationalUnit);
    appendDn(&distinguishedName, QStringLiteral("L="), options.locality);
    appendDn(&distinguishedName, QStringLiteral("ST="), options.state);
    if (!country.isEmpty())
        distinguishedName.append(QStringLiteral("C=%1").arg(country.toUpper()));
    appendDn(&distinguishedName, QStringLiteral("E="), options.email);
    return distinguishedName.join(QStringLiteral(", ")).toUtf8();
}

SECItem ecCurveParameters(SigningKey signingKey)
{
    // DER OBJECT IDENTIFIERs for prime256v1 (secp256r1 / NIST P-256) and
    // secp384r1 (NIST P-384).
    static constexpr unsigned char p256CurveBytes[] { 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07 };
    static constexpr unsigned char p384CurveBytes[] { 0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x22 };
    if (signingKey == SigningKey::EcdsaP384)
        return { siBuffer, const_cast<unsigned char*>(p384CurveBytes), sizeof(p384CurveBytes) };
    return { siBuffer, const_cast<unsigned char*>(p256CurveBytes), sizeof(p256CurveBytes) };
}

bool generateSigningKeypair(
    SlotHandle& slot, SigningKey signingKey, PrivateKeyHandle* privateKey, PublicKeyHandle* publicKey, QString* error)
{
    // Generate both halves as persistent token objects because NSS signing
    // later resolves the private key through the stored certificate.
    PK11RSAGenParams rsaParameters { 2048, 0x10001 };
    if (signingKey == SigningKey::Rsa3072)
        rsaParameters.keySizeInBits = 3072;
    else if (signingKey == SigningKey::Rsa4096)
        rsaParameters.keySizeInBits = 4096;
    const bool ec = signingKey == SigningKey::EcdsaP256 || signingKey == SigningKey::EcdsaP384;
    SECItem curveParameters = ecCurveParameters(signingKey);
    SECKEYPublicKey* pubKey = nullptr;
    SECKEYPrivateKey* privKey =
        PK11_GenerateKeyPair(slot.get(),
                             ec ? CKM_EC_KEY_PAIR_GEN : CKM_RSA_PKCS_KEY_PAIR_GEN,
                             ec ? static_cast<void*>(&curveParameters) : static_cast<void*>(&rsaParameters),
                             &pubKey,
                             PR_TRUE,
                             PR_TRUE,
                             nullptr);
    privateKey->reset(privKey);
    publicKey->reset(pubKey);
    if (!privKey || !pubKey) {
        // The helper consumes both handles; key generation already failed, so
        // its cleanup status is intentionally not reported.
        (void)paperbox::nss::deleteTokenKeypair(std::move(*privateKey), std::move(*publicKey));
        setError(error, QStringLiteral("Could not generate the signing key"));
        return false;
    }
    return true;
}

bool addSelfSignedExtensions(CERTCertificate* certificate, QString* error)
{
    // Mark the certificate for signing while keeping the extension encoding
    // under NSS ownership until the certificate is finalized.
    const unsigned char basicConstraintsBytes[] { 0x30, 0x00 };
    const unsigned char keyUsageBytes[] { 0x03, 0x02, 0x05, 0xc0 };
    void* extensions = CERT_StartCertExtensions(certificate);
    SECItem basicConstraints { siBuffer,
                               const_cast<unsigned char*>(basicConstraintsBytes),
                               sizeof(basicConstraintsBytes) };
    SECItem keyUsage { siBuffer, const_cast<unsigned char*>(keyUsageBytes), sizeof(keyUsageBytes) };
    const bool added = extensions
        && CERT_AddExtension(extensions, SEC_OID_X509_BASIC_CONSTRAINTS, &basicConstraints, PR_TRUE, PR_TRUE)
            == SECSuccess
        && CERT_AddExtension(extensions, SEC_OID_X509_KEY_USAGE, &keyUsage, PR_TRUE, PR_TRUE) == SECSuccess
        && CERT_FinishExtensions(extensions) == SECSuccess;
    if (!added) {
        setError(error, QStringLiteral("Could not add signing extensions to the certificate"));
        return false;
    }
    return true;
}

SECOidTag selfSignedSignatureAlgorithm(SigningKey signingKey)
{
    switch (signingKey) {
    case SigningKey::EcdsaP256:
        return SEC_OID_ANSIX962_ECDSA_SHA256_SIGNATURE;
    case SigningKey::EcdsaP384:
        return SEC_OID_ANSIX962_ECDSA_SHA384_SIGNATURE;
    case SigningKey::Rsa2048:
    case SigningKey::Rsa3072:
    case SigningKey::Rsa4096:
        return SEC_OID_PKCS1_SHA256_WITH_RSA_ENCRYPTION;
    }
    return SEC_OID_UNKNOWN;
}

bool encodeSignAndImport(SlotHandle& slot,
                         CertificateHandle& unsignedHandle,
                         PrivateKeyHandle& privateKey,
                         PublicKeyHandle& publicKey,
                         SigningKey signingKey,
                         const QString& nickname,
                         bool trustForVerification,
                         QString* error)
{
    // Encode, sign, and import as one operation; callers delete both token
    // keys if the certificate cannot be stored.
    ArenaHandle arena(PORT_NewArena(DER_DEFAULT_CHUNKSIZE));
    SECItem unsignedData { siBuffer, nullptr, 0 };
    SECAlgorithmID signatureAlgorithm { };
    SECItem derCertificate { siBuffer, nullptr, 0 };
    bool encoded = arena.get()
        && SECOID_SetAlgorithmID(arena.get(), &signatureAlgorithm, selfSignedSignatureAlgorithm(signingKey), nullptr)
            == SECSuccess;
    if (encoded) {
        unsignedHandle->signature = signatureAlgorithm;
        encoded = SEC_ASN1EncodeItem(arena.get(), &unsignedData, unsignedHandle.get(), CERT_CertificateTemplate);
    }
    if (encoded) {
        encoded = SEC_DerSignDataWithAlgorithmID(arena.get(),
                                                 &derCertificate,
                                                 unsignedData.data,
                                                 static_cast<int>(unsignedData.len),
                                                 privateKey.get(),
                                                 &signatureAlgorithm)
            == SECSuccess;
        unsignedHandle->signature = { };
    }
    CertificateHandle certificate(
        encoded ? CERT_NewTempCertificate(CERT_GetDefaultCertDB(), &derCertificate, nullptr, PR_FALSE, PR_TRUE)
                : nullptr);
    const QByteArray nicknameBytes = nickname.toUtf8();
    const bool imported = certificate
        && PK11_ImportCert(slot.get(), certificate.get(), privateKey->pkcs11ID, nicknameBytes.constData(), PR_FALSE)
            == SECSuccess;
    const QString importError = imported ? QString { } : nssError();
    if (!imported) {
        const QString keySuffix = keyRollbackSuffix(std::move(privateKey), std::move(publicKey));
        const QString action = certificate ? QStringLiteral("store the self-signed certificate in the NSS database")
                                           : QStringLiteral("decode the generated self-signed certificate");
        setError(error, QStringLiteral("Could not %1: %2%3").arg(action, importError, keySuffix));
        return false;
    }
    if (trustForVerification) {
        CERTCertTrust trust { };
        if (CERT_GetCertTrust(certificate.get(), &trust) != SECSuccess
            || grantSignerTrust(certificate.get(), trust) != SECSuccess) {
            QString failure = QStringLiteral("Could not trust the generated certificate: ") + nssError();
            if (SEC_DeletePermCertificate(certificate.get()) != SECSuccess)
                failure += QStringLiteral("; certificate rollback failed: ") + nssError();
            failure += keyRollbackSuffix(std::move(privateKey), std::move(publicKey));
            setError(error, failure);
            return false;
        }
    }
    return true;
}

// =============================================================================
// Certificate Listing
// =============================================================================

QList<CertificateRecord> listManagedCertificates(const QString& databasePath, bool trustedSigners, QString* error)
{
    clearError(error);
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadOnly, error))
        return { };
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    SlotHandle slot(PK11_GetInternalKeySlot());
    if (!slot) {
        setError(error, nssError());
        return { };
    }
    paperbox::nss::NssCertificateList certificates(PK11_ListCertsInSlot(slot.get()));
    QList<CertificateRecord> result;
    if (!certificates)
        return result;
    for (CERTCertListNode* node = CERT_LIST_HEAD(certificates.get()); !CERT_LIST_END(node, certificates.get());
         node = CERT_LIST_NEXT(node)) {
        if (!node->cert)
            continue;
        if (trustedSigners) {
            CERTCertTrust trust { };
            if (CERT_IsCACert(node->cert, nullptr) || CERT_GetCertTrust(node->cert, &trust) != SECSuccess
                || (trust.emailFlags & CERTDB_TRUSTED) == 0)
                continue;
        } else {
            PrivateKeyHandle privateKey(PK11_FindPrivateKeyFromCert(slot.get(), node->cert, nullptr));
            if (!privateKey)
                continue;
        }
        const CertificateIdentity identity = certificateIdentity(slot.get(), node->cert);
        if (!identity.sha256Fingerprint.isEmpty())
            result.append({ paperbox::nss::describeCertificate(node->cert), identity });
    }
    return result;
}

} // namespace

QList<CertificateRecord> listCertificates(const QString& databasePath, QString* error)
{
    return listManagedCertificates(databasePath, false, error);
}

QList<CertificateRecord> listTrustedSigners(const QString& databasePath, QString* error)
{
    return listManagedCertificates(databasePath, true, error);
}

// =============================================================================
// Signer Trust Management
// =============================================================================

std::optional<Model::Certificate>
inspectSignerCertificate(const QString& databasePath, const QByteArray& data, QString* error)
{
    clearError(error);
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadOnly, error))
        return std::nullopt;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    const auto certificate = decodeSignerCertificate(data, error);
    if (!certificate)
        return std::nullopt;
    return paperbox::nss::describeCertificate(certificate.get());
}

bool importTrustedSigner(const QString& databasePath, const QByteArray& data, const QString& nickname, QString* error)
{
    clearError(error);
    const QString name = nickname.trimmed();
    if (name.isEmpty() || name.size() > 128 || name.contains(QChar(0))) {
        setError(error, QStringLiteral("A certificate nickname of 1 to 128 characters without NUL is required"));
        return false;
    }
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    auto certificate = decodeSignerCertificate(data, error);
    if (!certificate)
        return false;
    SlotHandle slot(PK11_GetInternalKeySlot());
    if (!slot) {
        setError(error, nssError());
        return false;
    }
    const auto fingerprint = certificateFingerprint(certificate.get());
    auto existing = findCertificateInSlot(slot.get(), fingerprint);
    const QByteArray nameBytes = name.toUtf8();
    paperbox::nss::NssCertificateList certificates(PK11_ListCertsInSlot(slot.get()));
    if (!certificates) {
        setError(error, nssError());
        return false;
    }
    for (CERTCertListNode* node = CERT_LIST_HEAD(certificates.get()); !CERT_LIST_END(node, certificates.get());
         node = CERT_LIST_NEXT(node)) {
        if (node->cert && node->cert->nickname && nameBytes == node->cert->nickname
            && certificateFingerprint(node->cert) != fingerprint) {
            setError(error, QStringLiteral("That nickname belongs to a different certificate"));
            return false;
        }
    }
    const bool imported = !existing;
    CERTCertTrust originalTrust { };
    if (existing) {
        certificate = std::move(existing);
        if (CERT_GetCertTrust(certificate.get(), &originalTrust) != SECSuccess) {
            setError(error, nssError());
            return false;
        }
    }
    if (imported
        && PK11_ImportCert(slot.get(), certificate.get(), CK_INVALID_HANDLE, nameBytes.constData(), PR_FALSE)
            != SECSuccess) {
        setError(error, nssError());
        return false;
    }
    if (grantSignerTrust(certificate.get(), originalTrust) != SECSuccess) {
        QString failure = nssError();
        const auto rollback = imported
            ? SEC_DeletePermCertificate(certificate.get())
            : CERT_ChangeCertTrust(CERT_GetDefaultCertDB(), certificate.get(), &originalTrust);
        if (rollback != SECSuccess)
            failure += QStringLiteral("; certificate trust rollback failed: ") + nssError();
        setError(error, failure);
        return false;
    }
    return true;
}

bool removeSignerTrust(const QString& databasePath, const CertificateIdentity& identity, QString* error)
{
    clearError(error);
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    SlotHandle slot(PK11_GetInternalKeySlot());
    auto certificate = matchesSlot(identity, slot.get()) ? findCertificateInSlot(slot.get(), identity.sha256Fingerprint)
                                                         : CertificateHandle();
    if (!certificate || CERT_IsCACert(certificate.get(), nullptr)) {
        setError(error, QStringLiteral("The selected signer certificate was not found"));
        return false;
    }
    CERTCertTrust trust { };
    if (CERT_GetCertTrust(certificate.get(), &trust) != SECSuccess) {
        setError(error, nssError());
        return false;
    }
    if ((trust.emailFlags & CERTDB_TRUSTED) == 0)
        return true;
    // Leaving a terminal record without peer trust would explicitly distrust
    // the signer. Return to ordinary chain validation instead.
    trust.emailFlags &= ~(CERTDB_TRUSTED | CERTDB_TERMINAL_RECORD);
    if (CERT_ChangeCertTrust(CERT_GetDefaultCertDB(), certificate.get(), &trust) != SECSuccess) {
        setError(error, nssError());
        return false;
    }
    return true;
}

// =============================================================================
// Certificate & PKCS#12 Import
// =============================================================================

bool importCertificate(const QString& databasePath, const QByteArray& data, const QString& nickname, QString* error)
{
    clearError(error);
    if (data.isEmpty() || nickname.trimmed().isEmpty()) {
        setError(error, QStringLiteral("A certificate and nickname are required"));
        return false;
    }
    if (static_cast<quint64>(data.size()) > static_cast<quint64>(std::numeric_limits<int>::max())) {
        setError(error, QStringLiteral("The certificate data is too large"));
        return false;
    }
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    QByteArray package = data;
    CertificateHandle certificate(CERT_DecodeCertFromPackage(package.data(), static_cast<int>(package.size())));
    if (!certificate) {
        setError(error, QStringLiteral("The certificate data is invalid"));
        return false;
    }
    SlotHandle slot(PK11_GetInternalKeySlot());
    if (!slot) {
        setError(error, nssError());
        return false;
    }
    // Resolve the key before writing: a rejected reimport must not delete an
    // existing public-only certificate or change its nickname or trust.
    PrivateKeyHandle key(PK11_FindKeyByDERCert(slot.get(), certificate.get(), nullptr));
    if (!key) {
        setError(error, QStringLiteral("The certificate has no associated private key"));
        return false;
    }
    const QByteArray name = nickname.trimmed().toUtf8();
    const SECStatus status =
        PK11_ImportCert(slot.get(), certificate.get(), CK_INVALID_HANDLE, name.constData(), PR_FALSE);
    if (status != SECSuccess) {
        setError(error, nssError());
        return false;
    }
    return true;
}

bool importPkcs12(const QString& databasePath, const QByteArray& data, const QString& password, QString* error)
{
    clearError(error);
    if (data.isEmpty()) {
        setError(error, QStringLiteral("The PKCS#12 bundle is empty"));
        return false;
    }
    if (static_cast<quint64>(data.size()) > std::numeric_limits<unsigned long>::max()) {
        setError(error, QStringLiteral("The PKCS#12 bundle is too large"));
        return false;
    }
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;

    SensitiveBytes passwordBytes(encodePkcs12Password(password));
    SECItem passwordItem { siBuffer,
                           reinterpret_cast<unsigned char*>(passwordBytes.bytes.data()),
                           static_cast<unsigned int>(passwordBytes.bytes.size()) };
    // NSS receives an already-Unicode password below. Keep its legacy
    // UCS-2/ASCII conversion from transforming those bytes a second time.
    {
        Pkcs12ConversionGuard conversionGuard(paperbox::nss::nssMutex());
        SlotHandle slot(PK11_GetInternalKeySlot());
        if (!slot) {
            setError(error, nssError());
            return false;
        }
        SEC_PKCS12DecoderContext* decoder =
            SEC_PKCS12DecoderStart(&passwordItem, slot.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!decoder) {
            setError(error, QStringLiteral("Could not open the PKCS#12 bundle; check its password"));
            return false;
        }
        DecoderHandle decoderHandle(decoder);

        const bool updated = SEC_PKCS12DecoderUpdate(
                                 decoderHandle.get(),
                                 const_cast<unsigned char*>(reinterpret_cast<const unsigned char*>(data.constData())),
                                 static_cast<unsigned long>(data.size()))
            == SECSuccess;
        const PRErrorCode updateError = updated ? 0 : PR_GetError();
        if (!updated) {
            setError(error, QStringLiteral("Could not read the PKCS#12 bundle: %1").arg(nssError(updateError)));
            return false;
        }
        const bool verified = SEC_PKCS12DecoderVerify(decoderHandle.get()) == SECSuccess;
        const PRErrorCode verifyError = verified ? 0 : PR_GetError();
        if (!verified) {
            setError(error,
                     QStringLiteral("The PKCS#12 password is incorrect or its integrity check failed: %1")
                         .arg(nssError(verifyError)));
            return false;
        }
        const bool validated =
            SEC_PKCS12DecoderValidateBags(decoderHandle.get(), pkcs12NicknameCollision) == SECSuccess;
        const PRErrorCode validateError = validated ? 0 : PR_GetError();
        if (!validated) {
            setError(error,
                     QStringLiteral("The PKCS#12 bundle is invalid or unsupported: %1").arg(nssError(validateError)));
            return false;
        }
        // Rollback diffs all certificate fingerprints on the import slot:
        // PK11_ListCertsInSlot() covers keyless CA/intermediate/public-only
        // objects, fingerprints make nickname duplicates irrelevant, and
        // nssMutex serializes every in-process mutation. Only an external
        // writer on the same database could slip between the snapshots; NSS
        // provides no import transaction.
        const QSet<QByteArray> beforeImport = certificateFingerprintsInSlot(slot.get());
        const bool imported = SEC_PKCS12DecoderImportBags(decoderHandle.get()) == SECSuccess;
        if (!imported) {
            const PRErrorCode importError = PR_GetError();
            const QSet<QByteArray> afterImport = certificateFingerprintsInSlot(slot.get());
            int rollbackFailures = 0;
            for (const QByteArray& fingerprint : afterImport) {
                if (beforeImport.contains(fingerprint))
                    continue;
                CertificateHandle certificate = findCertificateInSlot(slot.get(), fingerprint);
                // A missing handle for a new fingerprint is itself a rollback
                // failure, not a skip.
                if (!certificate || deleteCertificateInSlot(slot.get(), certificate.get()) != SECSuccess) {
                    ++rollbackFailures;
                    paperbox::log::write(paperbox::log::Level::Warning,
                                         "Mu::Plugin",
                                         std::string("Could not roll back imported certificate: ")
                                             + nssError().toStdString());
                }
            }
            QString message = QStringLiteral("The PKCS#12 bundle could not be imported: %1").arg(nssError(importError));
            if (rollbackFailures > 0)
                message += rollbackFailures == 1
                    ? QStringLiteral(" One imported certificate could not be removed and remains in the database.")
                    : QStringLiteral(" %1 imported certificates could not be removed and remain in the database.")
                          .arg(rollbackFailures);
            setError(error, message);
            return false;
        }
    }

    return true;
}

// =============================================================================
// Self-Signed Certificate Creation
// =============================================================================

bool createSelfSignedCertificate(const QString& databasePath,
                                 const SelfSignedCertificateOptions& options,
                                 QString* error)
{
    clearError(error);
    QString nickname;
    QString commonName;
    QString country;
    PRTime validFrom = 0;
    PRTime validUntil = 0;
    if (!checkSelfSignedOptions(options, &nickname, &commonName, &country, &validFrom, &validUntil, error))
        return false;
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());

    bool validSubject = true;
    const QByteArray distinguishedNameBytes = buildDistinguishedNameBytes(options, commonName, country, &validSubject);
    if (!validSubject) {
        setError(error, QStringLiteral("The certificate subject contains invalid text"));
        return false;
    }
    CERTName* subject = CERT_AsciiToName(distinguishedNameBytes.constData());
    if (!subject) {
        setError(error, QStringLiteral("The certificate subject is invalid"));
        return false;
    }
    ArenaHandle subjectArena(subject->arena);

    SlotHandle slot(PK11_GetInternalKeySlot());
    if (!slot) {
        setError(error, nssError());
        return false;
    }
    PrivateKeyHandle privateKeyHandle;
    PublicKeyHandle publicKeyHandle;
    if (!generateSigningKeypair(slot, options.signingKey, &privateKeyHandle, &publicKeyHandle, error))
        return false;

    paperbox::nss::NssSubjectPublicKeyInfo publicKeyInfo(SECKEY_CreateSubjectPublicKeyInfo(publicKeyHandle.get()));
    paperbox::nss::NssCertificateRequest request(
        publicKeyInfo ? CERT_CreateCertificateRequest(subject, publicKeyInfo.get(), nullptr) : nullptr);
    paperbox::nss::NssValidity validity(CERT_CreateValidity(validFrom, validUntil));
    CERTCertificate* unsignedCertificate = request && validity
        ? CERT_CreateCertificate(QRandomGenerator::global()->generate() | 1U, subject, validity.get(), request.get())
        : nullptr;
    if (!unsignedCertificate) {
        const QString keySuffix = keyRollbackSuffix(std::move(privateKeyHandle), std::move(publicKeyHandle));
        setError(error, QStringLiteral("Could not construct the self-signed certificate") + keySuffix);
        return false;
    }
    CertificateHandle unsignedHandle(unsignedCertificate);
    if (!addSelfSignedExtensions(unsignedHandle.get(), error)) {
        const QString keySuffix = keyRollbackSuffix(std::move(privateKeyHandle), std::move(publicKeyHandle));
        if (error)
            error->append(keySuffix);
        return false;
    }
    return encodeSignAndImport(slot,
                               unsignedHandle,
                               privateKeyHandle,
                               publicKeyHandle,
                               options.signingKey,
                               nickname,
                               options.trustForVerification,
                               error);
}

// =============================================================================
// Certificate Deletion
// =============================================================================

bool deleteCertificate(const QString& databasePath, const CertificateIdentity& identity, QString* error)
{
    clearError(error);
    if (!ensureCertificateDatabase(databasePath, DatabaseAccess::ReadWrite, error))
        return false;
    std::lock_guard<std::mutex> lock(paperbox::nss::nssMutex());
    SlotHandle slot(PK11_GetInternalKeySlot());
    if (!matchesSlot(identity, slot.get())) {
        setError(error, QStringLiteral("The selected certificate was not found"));
        return false;
    }
    CertificateHandle certificate = findCertificateInSlot(slot.get(), identity.sha256Fingerprint);
    if (!certificate) {
        setError(error, QStringLiteral("The selected certificate was not found"));
        return false;
    }
    if (deleteCertificateInSlot(slot.get(), certificate.get()) != SECSuccess) {
        setError(error, nssError());
        return false;
    }
    return true;
}

} // namespace Mu::Plugin::Crypto::CertificateDatabase
