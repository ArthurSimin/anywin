/* CryptoAPI keys and symmetric encryption: AES (FIPS-197 / SP 800-38A known answers, CBC with
 * PKCS#7 padding on the final call, chaining across calls), RC4 known answers, CryptDeriveKey,
 * CryptImportKey / CryptExportKey, key parameters, hash-while-encrypting, and the RSA keys that are
 * not provided failing with NTE_BAD_ALGID. */
#include <windows.h>
#include <wincrypt.h>
#include <stdio.h>
#include <string.h>

static int fails;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        fails++;
}

static void hex(const BYTE *p, DWORD n, char *out)
{
    for (DWORD i = 0; i < n; i++)
        sprintf(out + 2 * i, "%02x", p[i]);
    out[2 * n] = 0;
}

static int eq_hex(const BYTE *p, DWORD n, const char *want)
{
    char buf[512];
    hex(p, n, buf);
    if (strcmp(buf, want)) {
        printf("     got  %s\n     want %s\n", buf, want);
        return 0;
    }
    return 1;
}

static void unhex(const char *s, BYTE *out)
{
    for (; s[0] && s[1]; s += 2)
        *out++ = (BYTE)((s[0] <= '9' ? s[0] - '0' : (s[0] | 32) - 'a' + 10) * 16 +
                        (s[1] <= '9' ? s[1] - '0' : (s[1] | 32) - 'a' + 10));
}

/* plaintext key blob */
static HCRYPTKEY import(HCRYPTPROV prov, ALG_ID alg, const BYTE *key, DWORD n, DWORD flags)
{
    BYTE blob[12 + 256];
    blob[0] = PLAINTEXTKEYBLOB;
    blob[1] = CUR_BLOB_VERSION;
    blob[2] = blob[3] = 0;
    memcpy(blob + 4, &alg, 4);
    memcpy(blob + 8, &n, 4);
    memcpy(blob + 12, key, n);
    HCRYPTKEY k = 0;
    if (!CryptImportKey(prov, blob, 12 + n, 0, flags, &k))
        return 0;
    return k;
}

static void set_mode(HCRYPTKEY k, DWORD mode) { CryptSetKeyParam(k, KP_MODE, (BYTE *)&mode, 0); }

int main(void)
{
    HCRYPTPROV prov = 0;
    check(CryptAcquireContextA(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT), "CryptAcquireContext");

    BYTE key[32], iv[16], buf[256];
    DWORD len;

    /* FIPS-197 AES-128 / 192 / 256 single-block, ECB (padding block follows on Final) */
    unhex("000102030405060708090a0b0c0d0e0f", key);
    HCRYPTKEY k = import(prov, CALG_AES_128, key, 16, 0);
    check(k != 0, "import AES-128 key");
    set_mode(k, CRYPT_MODE_ECB);
    unhex("00112233445566778899aabbccddeeff", buf);
    len = 16;
    check(CryptEncrypt(k, 0, FALSE, 0, buf, &len, sizeof buf) && len == 16, "AES-128 ECB encrypt (not final)");
    check(eq_hex(buf, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"), "AES-128 FIPS-197 ciphertext");
    len = 16;
    check(CryptDecrypt(k, 0, FALSE, 0, buf, &len) && len == 16, "AES-128 ECB decrypt (not final)");
    check(eq_hex(buf, 16, "00112233445566778899aabbccddeeff"), "AES-128 FIPS-197 round trip");
    CryptDestroyKey(k);

    unhex("000102030405060708090a0b0c0d0e0f1011121314151617", key);
    k = import(prov, CALG_AES_192, key, 24, 0);
    set_mode(k, CRYPT_MODE_ECB);
    unhex("00112233445566778899aabbccddeeff", buf);
    len = 16;
    CryptEncrypt(k, 0, FALSE, 0, buf, &len, sizeof buf);
    check(eq_hex(buf, 16, "dda97ca4864cdfe06eaf70a0ec0d7191"), "AES-192 FIPS-197 ciphertext");
    CryptDestroyKey(k);

    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    k = import(prov, CALG_AES_256, key, 32, 0);
    set_mode(k, CRYPT_MODE_ECB);
    unhex("00112233445566778899aabbccddeeff", buf);
    len = 16;
    CryptEncrypt(k, 0, FALSE, 0, buf, &len, sizeof buf);
    check(eq_hex(buf, 16, "8ea2b7ca516745bfeafc49904b496089"), "AES-256 FIPS-197 ciphertext");
    CryptDestroyKey(k);

    /* SP 800-38A F.2.1 CBC-AES128, two blocks, then the PKCS#7 padding block on the final call */
    unhex("2b7e151628aed2a6abf7158809cf4f3c", key);
    unhex("000102030405060708090a0b0c0d0e0f", iv);
    k = import(prov, CALG_AES_128, key, 16, 0);
    check(CryptSetKeyParam(k, KP_IV, iv, 0), "KP_IV");
    unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", buf);
    len = 32;
    check(CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf) && len == 48, "CBC encrypt final: 32 -> 48 bytes");
    check(eq_hex(buf, 48, "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b255e21d7100b988ffec32feeafaf23538"),
          "AES-128 CBC SP 800-38A ciphertext + padding block");
    len = 48;
    check(CryptDecrypt(k, 0, TRUE, 0, buf, &len) && len == 32, "CBC decrypt final strips padding");
    check(eq_hex(buf, 32, "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"), "CBC round trip");

    /* chaining over several calls equals one call; the IV is restored after the final call */
    unhex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51", buf);
    len = 16;
    CryptEncrypt(k, 0, FALSE, 0, buf, &len, sizeof buf);
    len = 16;
    CryptEncrypt(k, 0, FALSE, 0, buf + 16, &len, sizeof buf - 16);
    check(eq_hex(buf, 32, "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"), "chained CBC calls");
    len = 0;
    check(CryptEncrypt(k, 0, TRUE, 0, buf + 32, &len, sizeof buf - 32) && len == 16, "empty final call = padding block");
    check(eq_hex(buf + 32, 16, "55e21d7100b988ffec32feeafaf23538"), "padding block continues the chain");
    CryptDestroyKey(k);

    /* sizes, errors */
    unhex("2b7e151628aed2a6abf7158809cf4f3c", key);
    k = import(prov, CALG_AES_128, key, 16, 0);
    memcpy(buf, "The quick brown fox", 19);
    len = 19;
    check(CryptEncrypt(k, 0, TRUE, 0, NULL, &len, 0) && len == 32, "size query gives the padded length");
    len = 19;
    check(!CryptEncrypt(k, 0, TRUE, 0, buf, &len, 24) && GetLastError() == ERROR_MORE_DATA && len == 32,
          "short buffer: ERROR_MORE_DATA and the needed size");
    len = 19;
    check(CryptEncrypt(k, 0, TRUE, 0, buf, &len, 32) && len == 32, "zero IV CBC, 19 bytes -> 32");
    check(eq_hex(buf, 32, "16fa658731002ad6e34a2fa00f290d9fa1678727f212fdff1697627b2f65cc36"), "zero-IV CBC known answer");
    buf[31] ^= 1; /* corrupt the padding */
    len = 32;
    check(!CryptDecrypt(k, 0, TRUE, 0, buf, &len) && GetLastError() == (DWORD)NTE_BAD_DATA, "bad padding: NTE_BAD_DATA");
    len = 15;
    check(!CryptDecrypt(k, 0, TRUE, 0, buf, &len) && GetLastError() == (DWORD)NTE_BAD_DATA, "length not a block multiple");
    len = 5;
    check(!CryptEncrypt(k, 0, FALSE, 0, buf, &len, 16) && GetLastError() == (DWORD)NTE_BAD_DATA, "non-final needs whole blocks");
    DWORD v = 0, vl = 4;
    check(CryptGetKeyParam(k, KP_KEYLEN, (BYTE *)&v, &vl, 0) && v == 128, "KP_KEYLEN");
    vl = 4;
    check(CryptGetKeyParam(k, KP_ALGID, (BYTE *)&v, &vl, 0) && v == CALG_AES_128, "KP_ALGID");
    vl = 4;
    check(CryptGetKeyParam(k, KP_BLOCKLEN, (BYTE *)&v, &vl, 0) && v == 128, "KP_BLOCKLEN");
    vl = 4;
    check(CryptGetKeyParam(k, KP_MODE, (BYTE *)&v, &vl, 0) && v == CRYPT_MODE_CBC, "default mode is CBC");
    CryptDestroyKey(k);
    len = 16;
    check(!CryptEncrypt(k, 0, TRUE, 0, buf, &len, 32) && GetLastError() == (DWORD)NTE_BAD_KEY, "destroyed key: NTE_BAD_KEY");
    check(!CryptDestroyKey(k), "destroying twice fails");

    /* ECB with padding */
    k = import(prov, CALG_AES_128, key, 16, 0);
    set_mode(k, CRYPT_MODE_ECB);
    memcpy(buf, "hello", 5);
    len = 5;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, 32);
    check(len == 16 && eq_hex(buf, 16, "54116e8bb5470e432b4a6debc243a7ec"), "AES-128 ECB + padding known answer");
    CryptDestroyKey(k);
    unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key);
    k = import(prov, CALG_AES_256, key, 32, 0);
    memcpy(buf, "hello", 5);
    len = 5;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, 32);
    check(len == 16 && eq_hex(buf, 16, "91684487c34c3456eb4e901cef884a1e"), "AES-256 CBC known answer");
    CryptDestroyKey(k);

    /* RC4 */
    k = import(prov, CALG_RC4, (const BYTE *)"Key", 3, 0);
    memcpy(buf, "Plaintext", 9);
    len = 9;
    check(CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf) && len == 9, "RC4 encrypt");
    check(eq_hex(buf, 9, "bbf316e8d940af0ad3"), "RC4 known answer (Key / Plaintext)");
    len = 9;
    check(CryptDecrypt(k, 0, TRUE, 0, buf, &len) && !memcmp(buf, "Plaintext", 9), "RC4 round trip (state reset by final)");
    CryptDestroyKey(k);
    k = import(prov, CALG_RC4, (const BYTE *)"Wiki", 4, 0);
    memcpy(buf, "pedia", 5);
    len = 5;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf);
    check(eq_hex(buf, 5, "1021bf0420"), "RC4 known answer (Wiki / pedia)");
    CryptDestroyKey(k);
    k = import(prov, CALG_RC4, (const BYTE *)"Secret", 6, 0);
    memcpy(buf, "Attack at dawn", 14);
    len = 5;
    CryptEncrypt(k, 0, FALSE, 0, buf, &len, sizeof buf); /* a stream cipher carries on across calls */
    len = 9;
    CryptEncrypt(k, 0, TRUE, 0, buf + 5, &len, sizeof buf - 5);
    check(eq_hex(buf, 14, "45a01f645fc35b383552544b9bf5"), "RC4 in two calls (Secret / Attack at dawn)");
    CryptDestroyKey(k);

    /* CryptDeriveKey from a hash */
    HCRYPTHASH h = 0;
    check(CryptCreateHash(prov, CALG_SHA1, 0, 0, &h), "CryptCreateHash SHA-1");
    CryptHashData(h, (const BYTE *)"password", 8, 0);
    check(CryptDeriveKey(prov, CALG_AES_256, h, 0, &k), "CryptDeriveKey AES-256 from SHA-1 (stretched)");
    CryptDestroyHash(h);
    memcpy(buf, "derived key test", 16);
    len = 16;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf);
    check(len == 32 && eq_hex(buf, 32, "786ea4666caa96a26e47cb5a067e8584e7e2d4c68b5bc9ddf63b46726809880e"), "derived AES-256 key");
    CryptDestroyKey(k);
    CryptCreateHash(prov, CALG_MD5, 0, 0, &h);
    CryptHashData(h, (const BYTE *)"password", 8, 0);
    check(CryptDeriveKey(prov, CALG_AES_128, h, 0, &k), "CryptDeriveKey AES-128 from MD5");
    memcpy(buf, "derived key test", 16);
    len = 16;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf);
    check(len == 32 && eq_hex(buf, 32, "204cdd5f5262b36fd8bc7742a394959b0d6b3a24d3470140a486ef172ec1e27d"), "derived AES-128 key");
    CryptDestroyKey(k);
    CryptDestroyHash(h);
    CryptCreateHash(prov, CALG_MD5, 0, 0, &h);
    CryptHashData(h, (const BYTE *)"password", 8, 0);
    check(CryptDeriveKey(prov, CALG_RC4, h, 0, &k), "CryptDeriveKey RC4 from MD5");
    memcpy(buf, "derived key test", 16);
    len = 16;
    CryptEncrypt(k, 0, TRUE, 0, buf, &len, sizeof buf);
    check(eq_hex(buf, 16, "8c9d5954033e01c11a5dde418be30b25"), "derived RC4 key");
    CryptDestroyKey(k);
    CryptDestroyHash(h);

    /* generated keys: random, exportable only when asked, round trip through export / import */
    HCRYPTKEY g = 0, g2 = 0;
    check(CryptGenKey(prov, CALG_AES_256, CRYPT_EXPORTABLE, &g), "CryptGenKey AES-256 exportable");
    BYTE blob[64];
    len = sizeof blob;
    check(CryptExportKey(g, 0, PLAINTEXTKEYBLOB, 0, blob, &len) && len == 12 + 32, "export PLAINTEXTKEYBLOB");
    check(CryptImportKey(prov, blob, len, 0, 0, &g2), "import it again");
    memcpy(buf, "session data!", 13);
    len = 13;
    CryptEncrypt(g, 0, TRUE, 0, buf, &len, sizeof buf);
    DWORD len2 = len;
    check(CryptDecrypt(g2, 0, TRUE, 0, buf, &len2) && len2 == 13 && !memcmp(buf, "session data!", 13),
          "generated key decrypts with its copy");
    CryptDestroyKey(g);
    CryptDestroyKey(g2);
    check(CryptGenKey(prov, CALG_AES_128, 0, &g), "CryptGenKey AES-128 (not exportable)");
    len = sizeof blob;
    check(!CryptExportKey(g, 0, PLAINTEXTKEYBLOB, 0, blob, &len), "a non-exportable key cannot be exported");
    CryptDestroyKey(g);
    check(CryptGenKey(prov, CALG_RC4, (128u << 16), &g), "CryptGenKey RC4 128 bits");
    CryptDestroyKey(g);
    check(!CryptGenKey(prov, AT_KEYEXCHANGE, 0, &g) && GetLastError() == (DWORD)NTE_BAD_ALGID,
          "RSA key exchange keys: NTE_BAD_ALGID");
    check(!CryptGenKey(prov, AT_SIGNATURE, 0, &g) && GetLastError() == (DWORD)NTE_BAD_ALGID,
          "RSA signature keys: NTE_BAD_ALGID");
    check(!CryptGenKey(prov, CALG_DES, 0, &g) && GetLastError() == (DWORD)NTE_BAD_ALGID, "DES: NTE_BAD_ALGID");
    check(!CryptGenKey(0, CALG_AES_128, 0, &g), "bad provider handle");

    /* the plaintext may be hashed while it is encrypted */
    k = import(prov, CALG_AES_128, key, 16, 0);
    CryptCreateHash(prov, CALG_MD5, 0, 0, &h);
    memcpy(buf, "abc", 3);
    len = 3;
    check(CryptEncrypt(k, h, TRUE, 0, buf, &len, sizeof buf) && len == 16, "CryptEncrypt with a hash");
    BYTE dig[16];
    DWORD dl = 16;
    CryptGetHashParam(h, HP_HASHVAL, dig, &dl, 0);
    check(eq_hex(dig, 16, "900150983cd24fb0d6963f7d28e17f72"), "hash of the plaintext (MD5 abc)");
    CryptDestroyHash(h);
    CryptDestroyKey(k);

    CryptReleaseContext(prov, 0);
    printf("advapi32_crypt: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
