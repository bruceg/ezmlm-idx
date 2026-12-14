#include "byte.h"
#include "case.h"
#include "die.h"
#include "dmarc.h"
#include "dns.h"
#include "str.h"

static stralloc ddomain;

int dmarc_fetch(stralloc *out,const char *domain)
{
  if (!stralloc_copys(&ddomain,"_dmarc.")) die_nomem();
  if (!stralloc_cats(&ddomain,domain)) die_nomem();
  if (dns_txt(out,&ddomain) < 0) return -1;
  /* Check if it's really a DMARC record */
  if (out->len < 10) return 0;
  if (byte_diff(out->s,9,"v=DMARC1;")) return 0;
  return 1;
}

int dmarc_get(const stralloc *rec,const char *key,stralloc *out)
{
  const char *rp;
  const unsigned int keylen = str_len(key);
  const char *end = rec->s + rec->len;
  const char *tp;

  rp = rec->s;
  while (end - rp > keylen + 1) {
    if (byte_equal(rp,keylen,key) && (rp[keylen] == '=' || rp[keylen] == ' ')) {
      rp += keylen;
      /* Skip space before = */
      while (rp < end && *rp == ' ')
	++rp;
      /* Skip = */
      if (rp >= end || *rp++ != '=')
	return 0;
      /* Skip space after = */
      while (rp < end && *rp == ' ')
	++rp;
      /* Skip over to trailing ; */
      tp = rp;
      while (tp < end && *tp != ';')
	++tp;
      /* Trim space before ; */
      while (tp > rp && tp[-1] == ' ')
	--tp;
      /* Finally, can return */
      if (!stralloc_copyb(out,rp,tp - rp)) die_nomem();
      return 1;
    }
    while (rp < end && *rp++ != ';')
      ;
    while (rp < end && *rp == ' ')
      ++rp;
  }
  return 0;
}

/* The policies that make receivers reject or junk mail we relay as-is. */
static int is_enforcing(const stralloc *v)
{
  return (v->len == 6 && !case_diffb(v->s,6,"reject"))
    || (v->len == 10 && !case_diffb(v->s,10,"quarantine"));
}

/* RFC 9091: np= is for names without A, AAAA or MX. AAAA is not checked. */
static int domain_exists(const char *domain)
{
  static stralloc name = {0};
  static stralloc out = {0};

  if (!stralloc_copys(&name,domain)) die_nomem();
  if (dns_mx(&out,&name) < 0) return -1;
  if (out.len) return 1;
  if (dns_ip4(&out,&name) < 0) return -1;
  return out.len != 0;
}

/* Does DMARC ask receivers to reject or quarantine failing mail From: this
 * domain? Returns 1 or 0, or -1 if DNS failed. A domain's own record is
 * judged by p=. Without one it inherits from a parent: np= if the domain
 * does not exist, else sp=, else p=. pct= and t= are ignored, so a partly
 * enforced policy counts as enforced.
 * ponytail: the nearest parent record wins, so no public suffix list is
 * needed. It differs from the RFCs only if several parents have records. */
int dmarc_enforced(const char *domain)
{
  static stralloc rec = {0};
  static stralloc val = {0};
  const char *d = domain;
  int tries;
  int r;

  for (tries = 0; tries < 8 && *d; ++tries) {
    if ((r = dmarc_fetch(&rec,d)) < 0) return -1;
    if (r) {
      if (d != domain) {
	if (dmarc_get(&rec,"np",&val)) {
	  if ((r = domain_exists(domain)) < 0) return -1;
	  if (!r) return is_enforcing(&val);
	}
	if (dmarc_get(&rec,"sp",&val)) return is_enforcing(&val);
      }
      return dmarc_get(&rec,"p",&val) && is_enforcing(&val);
    }
    d += str_chr(d,'.');
    if (*d) ++d;
  }
  return 0;
}
