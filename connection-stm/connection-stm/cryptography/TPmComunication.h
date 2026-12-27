#ifndef QUAKEDB3_0_TPMCOMUNICATION_H
#define QUAKEDB3_0_TPMCOMUNICATION_H

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <tss2/tss2_esys.h>

#define MY_KEY_HANDLE 0x81000001


int tpm_init_key(TPMI_DH_PERSISTENT target_handle) {
    ESYS_CONTEXT *ctx = NULL;
    ESYS_TR tr_handle = ESYS_TR_NONE;
    ESYS_TR primary_handle = ESYS_TR_NONE;
    ESYS_TR persistent_handle = ESYS_TR_NONE;
    TPM2B_PUBLIC *out_public = NULL;
    TPM2B_CREATION_DATA *creation_data = NULL;
    TPM2B_DIGEST *creation_hash = NULL;
    TPMT_TK_CREATION *creation_ticket = NULL;
    TSS2_RC rc;
    int ret = -1;

    rc = Esys_Initialize(&ctx, NULL, NULL);
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_Initialize error: 0x%x\n", rc);
        return -1;
    }

    rc = Esys_TR_FromTPMPublic(
        ctx, target_handle,
        ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
        &tr_handle
    );
    if (rc == TSS2_RC_SUCCESS) {
        Esys_Finalize(&ctx);
        return 0;
    }

    TPM2B_SENSITIVE_CREATE in_sensitive = { 0 };
    TPM2B_PUBLIC in_public = {
        .size = 0,
        .publicArea = {
            .type = TPM2_ALG_ECC,
            .nameAlg = TPM2_ALG_SHA256,
            .objectAttributes = (
                TPMA_OBJECT_USERWITHAUTH |
                TPMA_OBJECT_SIGN_ENCRYPT |
                TPMA_OBJECT_FIXEDTPM |
                TPMA_OBJECT_FIXEDPARENT |
                TPMA_OBJECT_SENSITIVEDATAORIGIN
            ),
            .parameters.eccDetail = {
                .symmetric = { .algorithm = TPM2_ALG_NULL },
                .scheme = {
                    .scheme = TPM2_ALG_ECDSA,
                    .details.ecdsa.hashAlg = TPM2_ALG_SHA256
                },
                .curveID = TPM2_ECC_NIST_P256,
                .kdf = { .scheme = TPM2_ALG_NULL }
            },
            .unique.ecc = { .x = {0}, .y = {0} }
        }
    };

    TPM2B_DATA outside_info = { 0 };
    TPML_PCR_SELECTION creation_pcr = { 0 };

    rc = Esys_CreatePrimary(
        ctx,
        ESYS_TR_RH_OWNER,
        ESYS_TR_PASSWORD, ESYS_TR_NONE, ESYS_TR_NONE,
        &in_sensitive, &in_public, &outside_info, &creation_pcr,
        &primary_handle, &out_public, &creation_data, &creation_hash, &creation_ticket
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_CreatePrimary error: 0x%x\n", rc);
        goto cleanup;
    }

    rc = Esys_EvictControl(
        ctx,
        ESYS_TR_RH_OWNER,
        primary_handle,
        ESYS_TR_PASSWORD, ESYS_TR_NONE, ESYS_TR_NONE,
        target_handle,
        &persistent_handle
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_EvictControl error: 0x%x\n", rc);
        goto cleanup;
    }

    ret = 0;

cleanup:
    Esys_Free(out_public);
    Esys_Free(creation_data);
    Esys_Free(creation_hash);
    Esys_Free(creation_ticket);
    if (primary_handle != ESYS_TR_NONE) {
        Esys_FlushContext(ctx, primary_handle);
    }
    Esys_Finalize(&ctx);
    return ret;
}

int tpm_get_pubkey(TPMI_DH_PERSISTENT target_handle, uint8_t out_x[32], uint8_t out_y[32]) {
    ESYS_CONTEXT *ctx = NULL;
    ESYS_TR tr_handle = ESYS_TR_NONE;
    TPM2B_PUBLIC *out_public = NULL;
    TPM2B_NAME *name = NULL;
    TPM2B_NAME *qualified_name = NULL;
    TSS2_RC rc;
    int ret = -1;

    rc = Esys_Initialize(&ctx, NULL, NULL);
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_Initialize error: 0x%x\n", rc);
        return -1;
    }

    rc = Esys_TR_FromTPMPublic(
        ctx, target_handle,
        ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
        &tr_handle
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_TR_FromTPMPublic error: 0x%x\n", rc);
        Esys_Finalize(&ctx);
        return -1;
    }

    rc = Esys_ReadPublic(
        ctx, tr_handle,
        ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
        &out_public, &name, &qualified_name
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_ReadPublic error: 0x%x\n", rc);
        goto cleanup;
    }

    if (out_public->publicArea.unique.ecc.x.size == 32 &&
        out_public->publicArea.unique.ecc.y.size == 32) {
        memcpy(out_x, out_public->publicArea.unique.ecc.x.buffer, 32);
        memcpy(out_y, out_public->publicArea.unique.ecc.y.buffer, 32);
        ret = 0;
    }

cleanup:
    Esys_Free(out_public);
    Esys_Free(name);
    Esys_Free(qualified_name);
    Esys_Finalize(&ctx);
    return ret;
}

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    int err;
} TpmDerBuf;

static void tpm_der_free(TpmDerBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void tpm_der_append_raw(TpmDerBuf *b, const void *src, size_t n) {
    if (b->err || n == 0) return;
    if (b->len + n > b->cap) {
        size_t new_cap = b->cap ? b->cap * 2 : 256;
        while (new_cap < b->len + n) {
            new_cap *= 2;
        }
        uint8_t *p = (uint8_t *)realloc(b->data, new_cap);
        if (!p) {
            b->err = 1;
            return;
        }
        b->data = p;
        b->cap = new_cap;
    }
    memcpy(b->data + b->len, src, n);
    b->len += n;
}

static void tpm_der_append_tlv(TpmDerBuf *b, uint8_t tag, const uint8_t *val, size_t val_len) {
    uint8_t hdr[6];
    size_t hdr_len = 0;
    hdr[hdr_len++] = tag;
    if (val_len < 0x80) {
        hdr[hdr_len++] = (uint8_t)val_len;
    } else if (val_len <= 0xFF) {
        hdr[hdr_len++] = 0x81;
        hdr[hdr_len++] = (uint8_t)val_len;
    } else if (val_len <= 0xFFFF) {
        hdr[hdr_len++] = 0x82;
        hdr[hdr_len++] = (uint8_t)((val_len >> 8) & 0xFF);
        hdr[hdr_len++] = (uint8_t)(val_len & 0xFF);
    } else {
        hdr[hdr_len++] = 0x83;
        hdr[hdr_len++] = (uint8_t)((val_len >> 16) & 0xFF);
        hdr[hdr_len++] = (uint8_t)((val_len >> 8) & 0xFF);
        hdr[hdr_len++] = (uint8_t)(val_len & 0xFF);
    }
    tpm_der_append_raw(b, hdr, hdr_len);
    tpm_der_append_raw(b, val, val_len);
}

static void tpm_der_append_uint_be(TpmDerBuf *b, const uint8_t *be, size_t be_len) {
    while (be_len > 1 && be[0] == 0x00) {
        be++;
        be_len--;
    }
    if (be_len == 0) {
        uint8_t zero = 0;
        tpm_der_append_tlv(b, 0x02, &zero, 1);
        return;
    }
    if (be[0] & 0x80) {
        TpmDerBuf tmp = { 0 };
        uint8_t pad = 0x00;
        tpm_der_append_raw(&tmp, &pad, 1);
        tpm_der_append_raw(&tmp, be, be_len);
        if (tmp.err) {
            b->err = 1;
        } else {
            tpm_der_append_tlv(b, 0x02, tmp.data, tmp.len);
        }
        tpm_der_free(&tmp);
    } else {
        tpm_der_append_tlv(b, 0x02, be, be_len);
    }
}

static void tpm_der_append_rdn_utf8(TpmDerBuf *name_seq, const uint8_t *oid, size_t oid_len, const char *str) {
    TpmDerBuf atv = { 0 };
    TpmDerBuf seq = { 0 };
    tpm_der_append_tlv(&atv, 0x06, oid, oid_len);
    tpm_der_append_tlv(&atv, 0x0C, (const uint8_t *)str, strlen(str));
    tpm_der_append_tlv(&seq, 0x30, atv.data, atv.len);
    if (atv.err || seq.err) {
        name_seq->err = 1;
    } else {
        tpm_der_append_tlv(name_seq, 0x31, seq.data, seq.len);
    }
    tpm_der_free(&atv);
    tpm_der_free(&seq);
}

static void tpm_der_build_name(TpmDerBuf *out_name, const char *first_name, const char *last_name) {
    static const uint8_t OID_CN[] = { 0x55, 0x04, 0x03 }; // 2.5.4.3  commonName
    static const uint8_t OID_SN[] = { 0x55, 0x04, 0x04 }; // 2.5.4.4  surname
    static const uint8_t OID_GN[] = { 0x55, 0x04, 0x2A }; // 2.5.4.42 givenName

    size_t fn_len = strlen(first_name);
    size_t ln_len = strlen(last_name);
    char *full_name = (char *)malloc(fn_len + 1 + ln_len + 1);
    if (!full_name) {
        out_name->err = 1;
        return;
    }
    memcpy(full_name, first_name, fn_len);
    full_name[fn_len] = ' ';
    memcpy(full_name + fn_len + 1, last_name, ln_len + 1);

    TpmDerBuf rdns = { 0 };
    tpm_der_append_rdn_utf8(&rdns, OID_CN, sizeof(OID_CN), full_name);
    tpm_der_append_rdn_utf8(&rdns, OID_GN, sizeof(OID_GN), first_name);
    tpm_der_append_rdn_utf8(&rdns, OID_SN, sizeof(OID_SN), last_name);
    free(full_name);

    if (rdns.err) {
        out_name->err = 1;
    } else {
        tpm_der_append_tlv(out_name, 0x30, rdns.data, rdns.len);
    }
    tpm_der_free(&rdns);
}

static void tpm_der_append_x509_time(TpmDerBuf *validity_seq, int year, int month, int day, int hour, int min, int sec) {
    char buf[32];
    if (year >= 1950 && year <= 2049) {
        int n = snprintf(buf, sizeof(buf), "%02d%02d%02d%02d%02d%02dZ",
                         year % 100, month, day, hour, min, sec);
        tpm_der_append_tlv(validity_seq, 0x17, (const uint8_t *)buf, (size_t)n); // UTCTime
    } else {
        int n = snprintf(buf, sizeof(buf), "%04d%02d%02d%02d%02d%02dZ",
                         year, month, day, hour, min, sec);
        tpm_der_append_tlv(validity_seq, 0x18, (const uint8_t *)buf, (size_t)n); // GeneralizedTime
    }
}

static int tpm_is_valid_date(int year, int month, int day) {
    static const int days_in_month[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (year < 1970 || year > 9999 || month < 1 || month > 12 || day < 1) {
        return 0;
    }
    int max_day = days_in_month[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
        max_day = 29;
    }
    return day <= max_day;
}

static char *tpm_der_to_pem_cert(const uint8_t *der, size_t der_len) {
    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static const char hdr[] = "-----BEGIN CERTIFICATE-----\n";
    static const char ftr[] = "-----END CERTIFICATE-----\n";

    size_t b64_len = ((der_len + 2) / 3) * 4;
    size_t lines = (b64_len + 63) / 64;
    size_t total = (sizeof(hdr) - 1) + b64_len + lines + (sizeof(ftr) - 1) + 1;

    char *pem = (char *)malloc(total);
    if (!pem) return NULL;

    char *out = pem;
    memcpy(out, hdr, sizeof(hdr) - 1);
    out += sizeof(hdr) - 1;

    size_t col = 0;
    for (size_t i = 0; i < der_len; i += 3) {
        uint32_t v = ((uint32_t)der[i]) << 16;
        if (i + 1 < der_len) v |= ((uint32_t)der[i + 1]) << 8;
        if (i + 2 < der_len) v |= (uint32_t)der[i + 2];

        char quad[4];
        quad[0] = b64[(v >> 18) & 0x3F];
        quad[1] = b64[(v >> 12) & 0x3F];
        quad[2] = (i + 1 < der_len) ? b64[(v >> 6) & 0x3F] : '=';
        quad[3] = (i + 2 < der_len) ? b64[v & 0x3F] : '=';

        for (int k = 0; k < 4; k++) {
            *out++ = quad[k];
            if (++col == 64) {
                *out++ = '\n';
                col = 0;
            }
        }
    }
    if (col != 0) {
        *out++ = '\n';
    }
    memcpy(out, ftr, sizeof(ftr)); // includes trailing '\0'
    return pem;
}

static int tpm_sign_ecdsa_sha256(
    TPMI_DH_PERSISTENT target_handle,
    const uint8_t *data,
    size_t data_len,
    uint8_t out_r[64],
    size_t *out_r_len,
    uint8_t out_s[64],
    size_t *out_s_len
) {
    ESYS_CONTEXT *ctx = NULL;
    ESYS_TR key_tr = ESYS_TR_NONE;
    ESYS_TR seq_tr = ESYS_TR_NONE;
    TPM2B_DIGEST *digest = NULL;
    TPMT_TK_HASHCHECK *validation = NULL;
    TPMT_SIGNATURE *signature = NULL;
    TSS2_RC rc;
    int ret = -1;

    rc = Esys_Initialize(&ctx, NULL, NULL);
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_Initialize error: 0x%x\n", rc);
        return -1;
    }

    rc = Esys_TR_FromTPMPublic(
        ctx, target_handle,
        ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
        &key_tr
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_TR_FromTPMPublic error: 0x%x\n", rc);
        goto cleanup;
    }

    TPM2B_AUTH empty_auth = { .size = 0 };
    rc = Esys_TR_SetAuth(ctx, key_tr, &empty_auth);
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_TR_SetAuth error: 0x%x\n", rc);
        goto cleanup;
    }

    if (data_len <= TPM2_MAX_DIGEST_BUFFER) {
        TPM2B_MAX_BUFFER buf = { .size = (UINT16)data_len };
        memcpy(buf.buffer, data, data_len);
        rc = Esys_Hash(
            ctx,
            ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
            &buf,
            TPM2_ALG_SHA256,
            ESYS_TR_RH_OWNER,
            &digest,
            &validation
        );
        if (rc != TSS2_RC_SUCCESS) {
            fprintf(stderr, "Esys_Hash error: 0x%x\n", rc);
            goto cleanup;
        }
    } else {
        rc = Esys_HashSequenceStart(
            ctx,
            ESYS_TR_NONE, ESYS_TR_NONE, ESYS_TR_NONE,
            &empty_auth,
            TPM2_ALG_SHA256,
            &seq_tr
        );
        if (rc != TSS2_RC_SUCCESS) {
            fprintf(stderr, "Esys_HashSequenceStart error: 0x%x\n", rc);
            goto cleanup;
        }

        size_t offset = 0;
        while (data_len - offset > TPM2_MAX_DIGEST_BUFFER) {
            TPM2B_MAX_BUFFER chunk = { .size = TPM2_MAX_DIGEST_BUFFER };
            memcpy(chunk.buffer, data + offset, TPM2_MAX_DIGEST_BUFFER);
            rc = Esys_SequenceUpdate(
                ctx, seq_tr,
                ESYS_TR_PASSWORD, ESYS_TR_NONE, ESYS_TR_NONE,
                &chunk
            );
            if (rc != TSS2_RC_SUCCESS) {
                fprintf(stderr, "Esys_SequenceUpdate error: 0x%x\n", rc);
                goto cleanup;
            }
            offset += TPM2_MAX_DIGEST_BUFFER;
        }

        TPM2B_MAX_BUFFER last_chunk = { .size = (UINT16)(data_len - offset) };
        memcpy(last_chunk.buffer, data + offset, data_len - offset);
        rc = Esys_SequenceComplete(
            ctx, seq_tr,
            ESYS_TR_PASSWORD, ESYS_TR_NONE, ESYS_TR_NONE,
            &last_chunk,
            ESYS_TR_RH_OWNER,
            &digest,
            &validation
        );
        seq_tr = ESYS_TR_NONE; // flushed by SequenceComplete
        if (rc != TSS2_RC_SUCCESS) {
            fprintf(stderr, "Esys_SequenceComplete error: 0x%x\n", rc);
            goto cleanup;
        }
    }

    TPMT_SIG_SCHEME in_scheme = {
        .scheme = TPM2_ALG_ECDSA,
        .details.ecdsa.hashAlg = TPM2_ALG_SHA256
    };

    rc = Esys_Sign(
        ctx,
        key_tr,
        ESYS_TR_PASSWORD, ESYS_TR_NONE, ESYS_TR_NONE,
        digest,
        &in_scheme,
        validation,
        &signature
    );
    if (rc != TSS2_RC_SUCCESS) {
        fprintf(stderr, "Esys_Sign error: 0x%x\n", rc);
        goto cleanup;
    }

    UINT16 r_size = signature->signature.ecdsa.signatureR.size;
    UINT16 s_size = signature->signature.ecdsa.signatureS.size;
    if (r_size == 0 || r_size > 64 || s_size == 0 || s_size > 64) {
        fprintf(stderr, "Unexpected ECDSA signature size: r=%u s=%u\n", r_size, s_size);
        goto cleanup;
    }

    memcpy(out_r, signature->signature.ecdsa.signatureR.buffer, r_size);
    memcpy(out_s, signature->signature.ecdsa.signatureS.buffer, s_size);
    *out_r_len = r_size;
    *out_s_len = s_size;
    ret = 0;

cleanup:
    if (seq_tr != ESYS_TR_NONE) {
        Esys_FlushContext(ctx, seq_tr);
    }
    Esys_Free(digest);
    Esys_Free(validation);
    Esys_Free(signature);
    Esys_Finalize(&ctx);
    return ret;
}

/*
 * Creates a self-signed X.509 v3 certificate (PEM) signed by the ECC P-256 key in the TPM (target_handle).
 * Subject/Issuer contains: CN="<first_name> <last_name>", GN="<first_name>", SN="<last_name>".
 * Valid from current UTC time until the chosen date (valid_until_year-valid_until_month-valid_until_day 23:59:59Z).
 * Returns a heap-allocated PEM string (caller must free()), or NULL on error.
 */
char *tpm_create_cert(
    TPMI_DH_PERSISTENT target_handle,
    const char *first_name,
    const char *last_name,
    int valid_until_year,
    int valid_until_month,
    int valid_until_day
) {
    if (!first_name || !last_name || first_name[0] == '\0' || last_name[0] == '\0') {
        fprintf(stderr, "tpm_create_cert: first_name and last_name must not be empty\n");
        return NULL;
    }
    if (!tpm_is_valid_date(valid_until_year, valid_until_month, valid_until_day)) {
        fprintf(stderr, "tpm_create_cert: invalid date %04d-%02d-%02d\n",
                valid_until_year, valid_until_month, valid_until_day);
        return NULL;
    }

    time_t now = time(NULL);
    struct tm *tmp_tm = gmtime(&now);
    if (!tmp_tm) {
        return NULL;
    }
    struct tm now_utc = *tmp_tm;
    int nb_year = now_utc.tm_year + 1900;
    int nb_month = now_utc.tm_mon + 1;
    int nb_day = now_utc.tm_mday;

    if (valid_until_year < nb_year ||
        (valid_until_year == nb_year && valid_until_month < nb_month) ||
        (valid_until_year == nb_year && valid_until_month == nb_month && valid_until_day < nb_day)) {
        fprintf(stderr, "tpm_create_cert: expiration date %04d-%02d-%02d is in the past\n",
                valid_until_year, valid_until_month, valid_until_day);
        return NULL;
    }

    if (tpm_init_key(target_handle) != 0) {
        return NULL;
    }

    uint8_t pub_x[32];
    uint8_t pub_y[32];
    if (tpm_get_pubkey(target_handle, pub_x, pub_y) != 0) {
        return NULL;
    }

    // AlgorithmIdentifier: ecdsa-with-SHA256 (1.2.840.10045.4.3.2)
    static const uint8_t ALG_ECDSA_SHA256[] = {
        0x30, 0x0A,
        0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x04, 0x03, 0x02
    };
    // Version: [0] EXPLICIT INTEGER 2 (X.509 v3)
    static const uint8_t X509_VERSION_V3[] = {
        0xA0, 0x03, 0x02, 0x01, 0x02
    };
    // SubjectPublicKeyInfo algorithm: id-ecPublicKey (1.2.840.10045.2.1) + prime256v1 (1.2.840.10045.3.1.7)
    static const uint8_t SPKI_ALG_P256[] = {
        0x30, 0x13,
        0x06, 0x07, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01,
        0x06, 0x08, 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07
    };
    // X.509 v3 extensions: BasicConstraints (CA:FALSE) + KeyUsage (critical, digitalSignature)
    static const uint8_t X509_V3_EXTENSIONS[] = {
        0xA3, 0x1D,
        0x30, 0x1B,
        // BasicConstraints: 2.5.29.19 -> SEQUENCE {}
        0x30, 0x09,
        0x06, 0x03, 0x55, 0x1D, 0x13,
        0x04, 0x02, 0x30, 0x00,
        // KeyUsage: 2.5.29.15, critical=TRUE -> BIT STRING digitalSignature (bit 0)
        0x30, 0x0E,
        0x06, 0x03, 0x55, 0x1D, 0x0F,
        0x01, 0x01, 0xFF,
        0x04, 0x04, 0x03, 0x02, 0x07, 0x80
    };

    TpmDerBuf tbs_body = { 0 };
    TpmDerBuf tbs_cert = { 0 };
    TpmDerBuf name = { 0 };
    TpmDerBuf validity_body = { 0 };
    TpmDerBuf validity = { 0 };
    TpmDerBuf spki_body = { 0 };
    TpmDerBuf spki = { 0 };
    TpmDerBuf sig_seq_body = { 0 };
    TpmDerBuf sig_seq = { 0 };
    TpmDerBuf sig_bits = { 0 };
    TpmDerBuf cert_body = { 0 };
    TpmDerBuf cert_der = { 0 };
    char *pem = NULL;

    // 1. Version (v3)
    tpm_der_append_raw(&tbs_body, X509_VERSION_V3, sizeof(X509_VERSION_V3));

    // 2. SerialNumber (unique positive 64-bit serial number)
    static uint32_t serial_counter = 1;
    uint64_t serial_val = (((uint64_t)now & 0x7FFFFFFFULL) << 32) | (uint64_t)(serial_counter++);
    if (serial_val == 0) serial_val = 1;
    uint8_t serial_be[8];
    for (int i = 0; i < 8; i++) {
        serial_be[7 - i] = (uint8_t)((serial_val >> (i * 8)) & 0xFF);
    }
    tpm_der_append_uint_be(&tbs_body, serial_be, sizeof(serial_be));

    // 3. Signature algorithm
    tpm_der_append_raw(&tbs_body, ALG_ECDSA_SHA256, sizeof(ALG_ECDSA_SHA256));

    // 4. Issuer Name
    tpm_der_build_name(&name, first_name, last_name);
    tpm_der_append_raw(&tbs_body, name.data, name.len);

    // 5. Validity (notBefore = current UTC time, notAfter = chosen date 23:59:59Z)
    tpm_der_append_x509_time(&validity_body, nb_year, nb_month, nb_day,
                             now_utc.tm_hour, now_utc.tm_min, now_utc.tm_sec);
    tpm_der_append_x509_time(&validity_body, valid_until_year, valid_until_month, valid_until_day,
                             23, 59, 59);
    tpm_der_append_tlv(&validity, 0x30, validity_body.data, validity_body.len);
    tpm_der_append_raw(&tbs_body, validity.data, validity.len);

    // 6. Subject Name (self-signed: identical to Issuer)
    tpm_der_append_raw(&tbs_body, name.data, name.len);

    // 7. SubjectPublicKeyInfo (0x00 unused bits + 0x04 uncompressed point + X[32] + Y[32])
    uint8_t pub_bitstring[66];
    pub_bitstring[0] = 0x00;
    pub_bitstring[1] = 0x04;
    memcpy(pub_bitstring + 2, pub_x, 32);
    memcpy(pub_bitstring + 34, pub_y, 32);
    tpm_der_append_raw(&spki_body, SPKI_ALG_P256, sizeof(SPKI_ALG_P256));
    tpm_der_append_tlv(&spki_body, 0x03, pub_bitstring, sizeof(pub_bitstring));
    tpm_der_append_tlv(&spki, 0x30, spki_body.data, spki_body.len);
    tpm_der_append_raw(&tbs_body, spki.data, spki.len);

    // 8. Extensions (v3)
    tpm_der_append_raw(&tbs_body, X509_V3_EXTENSIONS, sizeof(X509_V3_EXTENSIONS));

    // Wrap TBSCertificate in SEQUENCE
    tpm_der_append_tlv(&tbs_cert, 0x30, tbs_body.data, tbs_body.len);
    if (name.err || validity_body.err || validity.err || spki_body.err || spki.err || tbs_body.err || tbs_cert.err) {
        goto cleanup;
    }

    // Sign TBSCertificate inside the TPM using target_handle
    uint8_t sig_r[64];
    uint8_t sig_s[64];
    size_t sig_r_len = 0;
    size_t sig_s_len = 0;
    if (tpm_sign_ecdsa_sha256(target_handle, tbs_cert.data, tbs_cert.len,
                              sig_r, &sig_r_len, sig_s, &sig_s_len) != 0) {
        goto cleanup;
    }

    // ECDSA-Sig-Value ::= SEQUENCE { r INTEGER, s INTEGER } -> BIT STRING
    tpm_der_append_uint_be(&sig_seq_body, sig_r, sig_r_len);
    tpm_der_append_uint_be(&sig_seq_body, sig_s, sig_s_len);
    tpm_der_append_tlv(&sig_seq, 0x30, sig_seq_body.data, sig_seq_body.len);

    uint8_t zero_unused = 0x00;
    tpm_der_append_raw(&sig_bits, &zero_unused, 1);
    tpm_der_append_raw(&sig_bits, sig_seq.data, sig_seq.len);

    // Certificate ::= SEQUENCE { tbsCertificate, signatureAlgorithm, signatureValue }
    tpm_der_append_raw(&cert_body, tbs_cert.data, tbs_cert.len);
    tpm_der_append_raw(&cert_body, ALG_ECDSA_SHA256, sizeof(ALG_ECDSA_SHA256));
    tpm_der_append_tlv(&cert_body, 0x03, sig_bits.data, sig_bits.len);
    tpm_der_append_tlv(&cert_der, 0x30, cert_body.data, cert_body.len);

    if (sig_seq_body.err || sig_seq.err || sig_bits.err || cert_body.err || cert_der.err) {
        goto cleanup;
    }

    pem = tpm_der_to_pem_cert(cert_der.data, cert_der.len);

cleanup:
    tpm_der_free(&tbs_body);
    tpm_der_free(&tbs_cert);
    tpm_der_free(&name);
    tpm_der_free(&validity_body);
    tpm_der_free(&validity);
    tpm_der_free(&spki_body);
    tpm_der_free(&spki);
    tpm_der_free(&sig_seq_body);
    tpm_der_free(&sig_seq);
    tpm_der_free(&sig_bits);
    tpm_der_free(&cert_body);
    tpm_der_free(&cert_der);
    return pem;
}

#endif // QUAKEDB3_0_TPMCOMUNICATION_H