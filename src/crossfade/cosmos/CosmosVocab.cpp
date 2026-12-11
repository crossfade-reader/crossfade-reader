#include "CosmosVocab.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <CosmosCase.h>
#include <I18n.h>
#include <strings.h>

#include <cstdio>
#include <cstring>

#include "CosmosSnapshot.h"

namespace cf::cosmos::vocab {
namespace {

struct Word {
  const char* key;
  StrId id;
};

// The transiting bodies the service names (its keys), the eight planets as the sky line names them.
const Word kBodies[] = {
    {"sun", StrId::STR_HORO_T_SUN},
    {"moon", StrId::STR_HORO_T_MOON},
    {"mercury", StrId::STR_COSMOS_PLANET_MERCURY},
    {"venus", StrId::STR_COSMOS_PLANET_VENUS},
    {"mars", StrId::STR_COSMOS_PLANET_MARS},
    {"jupiter", StrId::STR_COSMOS_PLANET_JUPITER},
    {"saturn", StrId::STR_COSMOS_PLANET_SATURN},
    {"uranus", StrId::STR_COSMOS_PLANET_URANUS},
    {"neptune", StrId::STR_COSMOS_PLANET_NEPTUNE},
    {"pluto", StrId::STR_COSMOS_PLANET_PLUTO},
    {"chiron", StrId::STR_HORO_T_CHIRON},
    {"true_node", StrId::STR_HORO_T_TRUE_NODE},
    {"mean_node", StrId::STR_HORO_T_MEAN_NODE},
    {"lilith", StrId::STR_HORO_T_LILITH},
    {"mean_lilith", StrId::STR_HORO_T_LILITH},
};

// The natal points, each with "natal" in the language's form for it ("Lune natale", "Radix-Mond").
const Word kNatal[] = {
    {"sun", StrId::STR_HORO_N_SUN},
    {"moon", StrId::STR_HORO_N_MOON},
    {"mercury", StrId::STR_HORO_N_MERCURY},
    {"venus", StrId::STR_HORO_N_VENUS},
    {"mars", StrId::STR_HORO_N_MARS},
    {"jupiter", StrId::STR_HORO_N_JUPITER},
    {"saturn", StrId::STR_HORO_N_SATURN},
    {"uranus", StrId::STR_HORO_N_URANUS},
    {"neptune", StrId::STR_HORO_N_NEPTUNE},
    {"pluto", StrId::STR_HORO_N_PLUTO},
    {"chiron", StrId::STR_HORO_N_CHIRON},
    {"true_node", StrId::STR_HORO_N_TRUE_NODE},
    {"mean_node", StrId::STR_HORO_N_MEAN_NODE},
    {"south_node", StrId::STR_HORO_N_SOUTH_NODE},
    {"lilith", StrId::STR_HORO_N_LILITH},
    {"mean_lilith", StrId::STR_HORO_N_LILITH},
    {"ascendant", StrId::STR_HORO_N_ASCENDANT},
    {"asc", StrId::STR_HORO_N_ASCENDANT},
    {"descendant", StrId::STR_HORO_N_DESCENDANT},
    {"dsc", StrId::STR_HORO_N_DESCENDANT},
    {"midheaven", StrId::STR_HORO_N_MIDHEAVEN},
    {"mc", StrId::STR_HORO_N_MIDHEAVEN},
    {"imum_coeli", StrId::STR_HORO_N_IC},
    {"ic", StrId::STR_HORO_N_IC},
};

const Word kAspects[] = {
    {"conjunction", StrId::STR_HORO_A_CONJUNCTION}, {"opposition", StrId::STR_HORO_A_OPPOSITION},
    {"square", StrId::STR_HORO_A_SQUARE},           {"trine", StrId::STR_HORO_A_TRINE},
    {"sextile", StrId::STR_HORO_A_SEXTILE},         {"quincunx", StrId::STR_HORO_A_QUINCUNX},
};

// Keywords and theme words: the one-word tags of CosmosSummaryTables.h, then the saved answers' themes and keywords.
const Word kWords[] = {
    {"communication", StrId::STR_HORO_K_COMMUNICATION},
    {"dialogue", StrId::STR_HORO_K_DIALOGUE},
    {"listening", StrId::STR_HORO_K_LISTENING},
    {"debate", StrId::STR_HORO_K_DEBATE},
    {"misunderstandings", StrId::STR_HORO_K_MISUNDERSTANDINGS},
    {"clarity", StrId::STR_HORO_K_CLARITY},
    {"writing", StrId::STR_HORO_K_WRITING},
    {"negotiation", StrId::STR_HORO_K_NEGOTIATION},
    {"focus", StrId::STR_HORO_K_FOCUS},
    {"planning", StrId::STR_HORO_K_PLANNING},
    {"overthinking", StrId::STR_HORO_K_OVERTHINKING},
    {"love", StrId::STR_HORO_K_LOVE},
    {"romance", StrId::STR_HORO_K_ROMANCE},
    {"affection", StrId::STR_HORO_K_AFFECTION},
    {"relationships", StrId::STR_HORO_K_RELATIONSHIPS},
    {"commitment", StrId::STR_HORO_K_COMMITMENT},
    {"intimacy", StrId::STR_HORO_K_INTIMACY},
    {"partnership", StrId::STR_HORO_K_PARTNERSHIP},
    {"mood", StrId::STR_HORO_K_MOOD},
    {"sensitivity", StrId::STR_HORO_K_SENSITIVITY},
    {"career", StrId::STR_HORO_K_CAREER},
    {"work", StrId::STR_HORO_K_WORK},
    {"ambition", StrId::STR_HORO_K_AMBITION},
    {"authority", StrId::STR_HORO_K_AUTHORITY},
    {"responsibility", StrId::STR_HORO_K_RESPONSIBILITY},
    {"productivity", StrId::STR_HORO_K_PRODUCTIVITY},
    {"frustration", StrId::STR_HORO_K_FRUSTRATION},
    {"money", StrId::STR_HORO_K_MONEY},
    {"finances", StrId::STR_HORO_K_FINANCES},
    {"spending", StrId::STR_HORO_K_SPENDING},
    {"resources", StrId::STR_HORO_K_RESOURCES},
    {"health", StrId::STR_HORO_K_HEALTH},
    {"energy", StrId::STR_HORO_K_ENERGY},
    {"vitality", StrId::STR_HORO_K_VITALITY},
    {"stress", StrId::STR_HORO_K_STRESS},
    {"conflict", StrId::STR_HORO_K_CONFLICT},
    {"drive", StrId::STR_HORO_K_DRIVE},
    {"fatigue", StrId::STR_HORO_K_FATIGUE},
    {"home", StrId::STR_HORO_K_HOME},
    {"family", StrId::STR_HORO_K_FAMILY},
    {"roots", StrId::STR_HORO_K_ROOTS},
    {"nesting", StrId::STR_HORO_K_NESTING},
    {"creativity", StrId::STR_HORO_K_CREATIVITY},
    {"play", StrId::STR_HORO_K_PLAY},
    {"joy", StrId::STR_HORO_K_JOY},
    {"intensity", StrId::STR_HORO_K_INTENSITY},
    {"transformation", StrId::STR_HORO_K_TRANSFORMATION},
    {"endings", StrId::STR_HORO_K_ENDINGS},
    {"growth", StrId::STR_HORO_K_GROWTH},
    {"opportunity", StrId::STR_HORO_K_OPPORTUNITY},
    {"confidence", StrId::STR_HORO_K_CONFIDENCE},
    {"mentors", StrId::STR_HORO_K_MENTORS},
    {"luck", StrId::STR_HORO_K_LUCK},
    {"generosity", StrId::STR_HORO_K_GENEROSITY},
    {"rest", StrId::STR_HORO_K_REST},
    {"dreams", StrId::STR_HORO_K_DREAMS},
    {"reflection", StrId::STR_HORO_K_REFLECTION},
    {"solitude", StrId::STR_HORO_K_SOLITUDE},
    {"intuition", StrId::STR_HORO_K_INTUITION},
    {"retreat", StrId::STR_HORO_K_RETREAT},
    {"boundaries", StrId::STR_HORO_K_BOUNDARIES},
    {"patience", StrId::STR_HORO_K_PATIENCE},
    {"discipline", StrId::STR_HORO_K_DISCIPLINE},
    {"structure", StrId::STR_HORO_K_STRUCTURE},
    {"travel", StrId::STR_HORO_K_TRAVEL},
    {"learning", StrId::STR_HORO_K_LEARNING},
    {"publishing", StrId::STR_HORO_K_PUBLISHING},
    {"teaching", StrId::STR_HORO_K_TEACHING},
    {"study", StrId::STR_HORO_K_STUDY},
    {"stability", StrId::STR_HORO_K_STABILITY},
    {"sensuality", StrId::STR_HORO_K_SENSUALITY},
    {"practicality", StrId::STR_HORO_K_PRACTICALITY},
    {"balance", StrId::STR_HORO_K_BALANCE},
    {"nurturing", StrId::STR_HORO_K_NURTURING},
    {"emotion", StrId::STR_HORO_K_EMOTION},
    {"tenderness", StrId::STR_HORO_K_TENDERNESS},
    {"expansion", StrId::STR_HORO_K_EXPANSION},
    {"renewal", StrId::STR_HORO_K_RENEWAL},
};

template <size_t N>
const char* find(const Word (&table)[N], const char* key) {
  if (!key || !*key) return nullptr;
  for (const Word& w : table) {
    if (strcasecmp(w.key, key) == 0) return I18N.get(w.id);
  }
  return nullptr;
}

}  // namespace

bool translated() { return I18N.getLanguage() != Language::EN && strcmp(tr(STR_HORO_VOCAB), "en") != 0; }

void transitName(const char* planet, const char* aspect, const char* natal, const char* label, char* out,
                 const size_t cap) {
  if (cap == 0) return;
  const char* parts[3] = {find(kBodies, planet), find(kAspects, aspect), find(kNatal, natal)};
  if (!translated() || !parts[0] || !parts[1] || !parts[2]) {
    snapshot::transitTitle(label, out, cap);
    return;
  }
  // "{1}", "{2}", "{3}" in the language's order; any other text as it stands.
  size_t used = 0;
  out[0] = '\0';
  for (const char* p = tr(STR_HORO_TRANSIT_LABEL); *p && used + 1 < cap;) {
    if (p[0] == '{' && p[1] >= '1' && p[1] <= '3' && p[2] == '}') {
      used += snprintf(out + used, cap - used, "%s", parts[p[1] - '1']);
      if (used >= cap) used = cap - 1;
      p += 3;
      continue;
    }
    out[used++] = *p++;
    out[used] = '\0';
  }
}

bool word(const char* in, char* out, const size_t cap) {
  if (cap == 0) return false;
  char sent[48];  // the service's word (in and out may be the same buffer)
  snprintf(sent, sizeof(sent), "%s", in ? in : "");
  const char* to = translated() ? find(kWords, sent) : nullptr;
  if (!to) {
    if (out != in) snprintf(out, cap, "%s", sent);
    return false;
  }
  snprintf(out, cap, "%s", to);
  const bool turkic = I18N.getLanguage() == Language::TR || I18N.getLanguage() == Language::AZ;
  if (sent[0] >= 'A' && sent[0] <= 'Z') ::cosmos::casing::upperFirst(out, cap, turkic);
  return true;
}

}  // namespace cf::cosmos::vocab

namespace cf::cosmos {

void transitName(const Reading::Transit& t, char* out, const size_t cap) {
  vocab::transitName(t.planet, t.aspect, t.natal, t.label, out, cap);
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
