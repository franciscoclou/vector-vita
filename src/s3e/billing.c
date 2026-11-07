/* s3eAndroidGooglePlayBilling, emulated: every purchase succeeds at once,
 * free. The game then grants it through its own code, as after a real
 * Google Play purchase (coins, unlocks).
 *
 * Vector 1.2.0's store (docs/RE_NOTES.md "Shop"):
 *   - The store constructor 0x4a0d0dec checks the extension loads
 *     (0x4a001158), then Start(public key) (slot 2), Register(2, restore),
 *     Register(0, purchase), Register(3, consume) (slot 0), and sets
 *     store[9] ("Google Play ready"). Without it every buy button is dead.
 *   - A buy calls RequestPurchase(product_id, 1, payload) (slot 5,
 *     wrapper 0x4a001324).
 *   - The purchase callback 0x4a0d162c takes
 *     { const char *error; int32 status; purchase *p }, status 0 = OK; it
 *     grants p->product_id (0x4a0cf6b0) and, when p->payload matches what it
 *     sent, consumes p->token (slot 9).
 *
 * Slots, from the wrappers' loads (table base = the word after their
 * "loaded" flag): 0 Register, 1 UnRegister, 2 Start, 3 Stop, 4 IsSupported,
 * 5 RequestPurchase, 6 RequestProductInformation, 7 -, 8 Restore,
 * 9 ConsumeItem, as Marmalade's s3eAndroidGooglePlayBilling declares them.
 *
 * Callbacks go out from the main thread's s3eDeviceYield, not from inside
 * the game's own call, as the real extension delivers them.
 */
#include "s3e/s3e_internal.h"

#include <stdio.h>
#include <string.h>

#define BILLING_HASH 0xe13464e5u
#define NSLOTS 10

enum { CB_PURCHASE = 0, CB_LIST = 1, CB_RESTORE = 2, CB_CONSUME = 3, NCB = 4 };

/* Marmalade's s3eAndroidGooglePlayBillingPurchase: int64 time at 0x10. */
typedef struct {
    const char *order_id;       /* 0x00 */
    const char *package_id;     /* 0x04 */
    const char *product_id;     /* 0x08 */
    int32_t pad;                /* 0x0c */
    int64_t purchase_time;      /* 0x10 */
    int32_t purchase_state;     /* 0x18 */
    const char *token;          /* 0x1c */
    const char *payload;        /* 0x20 */
    const char *json;           /* 0x24 */
    const char *signature;      /* 0x28 */
} vec_purchase;

typedef struct {
    const char *error;
    int32_t status;             /* 0 = S3E_ANDROIDGOOGLEPLAYBILLING_RESULT_OK */
    vec_purchase *purchase;
} vec_purchase_response;

static struct { s3eCallback fn; void *ud; } s_cb[NCB];

/* One pending purchase at a time: the game's dialogs lock their buttons
 * until the answer arrives. */
static int s_pending;
static char s_product[128], s_payload[128];
static vec_purchase s_purchase;
static vec_purchase_response s_response;

static int32_t bill_register(int32_t id, s3eCallback fn, void *ud)
{
    if (id < 0 || id >= NCB)
        return S3E_RESULT_ERROR;
    s_cb[id].fn = fn;
    s_cb[id].ud = ud;
    return S3E_RESULT_SUCCESS;
}

static int32_t bill_unregister(int32_t id, s3eCallback fn)
{
    if (id >= 0 && id < NCB && s_cb[id].fn == fn)
        s_cb[id].fn = NULL;
    return S3E_RESULT_SUCCESS;
}

static void bill_start(const char *key) { LOGI("billing: started"); }
static void bill_stop(void) {}
static int32_t bill_is_supported(void) { return 1; }

static void bill_request_purchase(const char *product, int32_t in_app, const char *payload)
{
    LOGI("billing: purchase %s (free)", product ? product : "(null)");
    if (!product)
        return;
    snprintf(s_product, sizeof(s_product), "%s", product);
    snprintf(s_payload, sizeof(s_payload), "%s", payload ? payload : "");
    s_pending = 1;
}

static void bill_request_product_info(const char **skus, int32_t n, const char **subs, int32_t m)
{
    LOGI("billing: product information for %d items (not answered)", (int)n);
}

static void bill_restore(void) {}

static void bill_consume(const char *token)
{
    LOGI("billing: consumed %s", token ? token : "");
}

static void bill_unused(void) { LOGW("billing: slot 7 called"); }

static const void *const s_table[NSLOTS] = {
    (void *)bill_register, (void *)bill_unregister, (void *)bill_start, (void *)bill_stop,
    (void *)bill_is_supported, (void *)bill_request_purchase, (void *)bill_request_product_info,
    (void *)bill_unused, (void *)bill_restore, (void *)bill_consume,
};

int vec_billing_ext(uint32_t hash, void *table, uint32_t size)
{
    if (hash != BILLING_HASH || !table || size != sizeof(s_table))
        return 0;
    memcpy(table, s_table, size);
    LOGI("s3eExtGetHash: s3eAndroidGooglePlayBilling provided (free purchases)");
    return 1;
}

/* Main thread, from s3eDeviceYield. */
void vec_billing_poll(void)
{
    if (!s_pending)
        return;
    s_pending = 0;
    memset(&s_purchase, 0, sizeof(s_purchase));
    s_purchase.order_id = "vita";
    s_purchase.package_id = "com.nekki.vector";
    s_purchase.product_id = s_product;
    s_purchase.token = "vita";
    s_purchase.payload = s_payload;   /* the game consumes it when this matches */
    s_purchase.json = "";
    s_purchase.signature = "";
    s_response.error = "";
    s_response.status = 0;
    s_response.purchase = &s_purchase;
    if (s_cb[CB_PURCHASE].fn) {
        LOGI("billing: %s purchased", s_product);
        s_cb[CB_PURCHASE].fn(&s_response, s_cb[CB_PURCHASE].ud);
    }
}
