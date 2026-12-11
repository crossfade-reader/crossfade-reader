#include <CosmosCase.h>
#include <I18n.h>
#include <gtest/gtest.h>

#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "crossfade/cosmos/CosmosVocab.h"

// The horoscope vocabulary (src/crossfade/cosmos/CosmosVocab, I18n STR_HORO_*): the translation files have every
// key where a language has the vocabulary, the transit label's pieces are all there, and the names come out whole.

namespace {

namespace vocab = cf::cosmos::vocab;

std::string translations(const std::string& name) {
  std::string path = __FILE__;
  return path.substr(0, path.find_last_of('/') + 1) + "../../lib/I18n/translations/" + name;
}

// KEY: "value" lines, as scripts/gen_i18n.py reads them (escapes left as written).
std::map<std::string, std::string> yaml(const std::string& path) {
  std::map<std::string, std::string> out;
  std::ifstream file(path);
  std::string line;
  while (std::getline(file, line)) {
    const size_t colon = line.find(": \"");
    if (colon == std::string::npos || line.empty() || line[0] == '#' || line.back() != '"') continue;
    out[line.substr(0, colon)] = line.substr(colon + 3, line.size() - colon - 4);
  }
  return out;
}

const char* const kLanguageFiles[] = {
    "arabic.yaml",    "azerbaijani.yaml", "belarusian.yaml", "bosnian.yaml",   "bulgarian.yaml",    "catalan.yaml",
    "czech.yaml",     "danish.yaml",      "dutch.yaml",      "finnish.yaml",   "french.yaml",       "german.yaml",
    "hebrew.yaml",    "hungarian.yaml",   "indonesia.yaml",  "italian.yaml",   "kazakh.yaml",       "lithuanian.yaml",
    "norwegian.yaml", "persian.yaml",     "polish.yaml",     "portuguese-BR.yaml", "portuguese-PT.yaml",
    "romanian.yaml",  "russian.yaml",     "slovak.yaml",     "slovenian.yaml", "spanish.yaml",      "swedish.yaml",
    "turkish.yaml",   "ukrainian.yaml",   "valencian.yaml",  "vietnamese.yaml",
};

int count(const std::string& s, const std::string& what) {
  int n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
  return n;
}

struct LanguageGuard {
  ~LanguageGuard() { I18N.setLanguage(Language::EN); }
};

}  // namespace

// A language that has the vocabulary has all of it (a word left out would come out in English beside its own).
TEST(Vocab, EveryLanguageWithTheVocabularyHasEveryWord) {
  const auto english = yaml(translations("english.yaml"));
  std::vector<std::string> keys;
  for (const auto& [key, value] : english) {
    if (key.rfind("STR_HORO_", 0) == 0) keys.push_back(key);
  }
  ASSERT_GT(keys.size(), 100u);
  EXPECT_EQ(english.at("STR_HORO_VOCAB"), "en");
  int languages = 0;
  for (const char* name : kLanguageFiles) {
    const auto lang = yaml(translations(name));
    const auto marker = lang.find("STR_HORO_VOCAB");
    if (marker == lang.end() || marker->second.empty() || marker->second == "en") continue;
    ++languages;
    for (const auto& key : keys) {
      const auto it = lang.find(key);
      EXPECT_TRUE(it != lang.end() && !it->second.empty()) << name << " lacks " << key;
    }
    const std::string label = lang.at("STR_HORO_TRANSIT_LABEL");
    for (const char* piece : {"{1}", "{2}", "{3}"}) EXPECT_EQ(count(label, piece), 1) << name << ": " << label;
  }
  std::fprintf(stderr, "  languages with the horoscope vocabulary: %d\n", languages);
}

// English, and a language without the vocabulary, show the service's label as it always was.
TEST(Vocab, EnglishKeepsTheServiceLabel) {
  LanguageGuard guard;
  I18N.setLanguage(Language::EN);
  EXPECT_FALSE(vocab::translated());
  char out[80];
  vocab::transitName("venus", "trine", "moon", "Venus Trine Natal Moon", out, sizeof(out));
  EXPECT_STREQ(out, "Venus trine natal Moon");
  vocab::transitName("sun", "opposition", "true_node", "Sun Opposition Natal True Node", out, sizeof(out));
  EXPECT_STREQ(out, "Sun opposition natal True Node");
  EXPECT_FALSE(vocab::word("Stability", out, sizeof(out)));
  EXPECT_STREQ(out, "Stability");
}

// Every language that has the vocabulary names every transit of the saved answers whole: no piece left as a
// placeholder, nothing doubled, and an unknown key gives the service's label.
TEST(Vocab, EveryLanguageNamesTransitsWhole) {
  LanguageGuard guard;
  struct Case {
    const char *planet, *aspect, *natal, *label;
  };
  const Case kCases[] = {
      {"mercury", "opposition", "mercury", "Mercury Opposition Natal Mercury"},
      {"sun", "conjunction", "pluto", "Sun Conjunction Natal Pluto"},
      {"sun", "opposition", "true_node", "Sun Opposition Natal True Node"},
      {"venus", "trine", "midheaven", "Venus Trine Natal Midheaven"},
      {"uranus", "quincunx", "venus", "Uranus Quincunx Natal Venus"},
      {"moon", "sextile", "venus", "Moon Sextile Natal Venus"},
  };
  for (uint8_t i = 1; i < static_cast<uint8_t>(Language::_COUNT); ++i) {
    I18N.setLanguage(static_cast<Language>(i));
    if (!vocab::translated()) continue;
    for (const Case& c : kCases) {
      char out[80];
      vocab::transitName(c.planet, c.aspect, c.natal, c.label, out, sizeof(out));
      const std::string s = out;
      EXPECT_EQ(s.find('{'), std::string::npos) << s;
      EXPECT_EQ(s.find("  "), std::string::npos) << s;
      EXPECT_NE(s, "") << c.label;
    }
    char out[80];
    vocab::transitName("north_node", "trine", "moon", "North Node Trine Natal Moon", out, sizeof(out));
    EXPECT_STREQ(out, "North node trine natal Moon");
    EXPECT_FALSE(vocab::word("Serendipity", out, sizeof(out)));
    EXPECT_STREQ(out, "Serendipity");
  }
}

TEST(Case, FirstLetterOfTheScriptsWithCase) {
  using namespace cosmos::casing;
  char s[32];
  const auto up = [&](const char* in, bool turkic = false) {
    std::snprintf(s, sizeof(s), "%s", in);
    return std::string(upperFirst(s, sizeof(s), turkic));
  };
  const auto low = [&](const char* in, bool turkic = false) {
    std::snprintf(s, sizeof(s), "%s", in);
    return std::string(lowerFirst(s, sizeof(s), turkic));
  };
  EXPECT_EQ(up("el amor"), "El amor");
  EXPECT_EQ(up("énergie"), "Énergie");
  EXPECT_EQ(up("łatwo"), "Łatwo");
  EXPECT_EQ(up("şans"), "Şans");
  EXPECT_EQ(up("ștefan"), "Ștefan");
  EXPECT_EQ(up("ước mơ"), "Ước mơ");
  EXPECT_EQ(up("ạ"), "Ạ");
  EXPECT_EQ(up("любовь"), "Любовь");
  EXPECT_EQ(up("ёлка"), "Ёлка");
  EXPECT_EQ(up("ғашық"), "Ғашық");
  EXPECT_EQ(up("ўсё"), "Ўсё");
  EXPECT_EQ(up("ішкі"), "Ішкі");
  EXPECT_EQ(up("әдемі"), "Әдемі");
  EXPECT_EQ(up("ß"), "ß");
  EXPECT_EQ(up("אהבה"), "אהבה");
  EXPECT_EQ(up("istek", true), "İstek");
  EXPECT_EQ(up("ışık", true), "Işık");
  EXPECT_EQ(low("Énergie"), "énergie");
  EXPECT_EQ(low("Любовь"), "любовь");
  EXPECT_EQ(low("Ĺ"), "ĺ");
  EXPECT_EQ(low("Iş", true), "ış");
  EXPECT_EQ(low("İş", true), "iş");
  EXPECT_EQ(low("Ə"), "ə");
}

// Each language's own words for one transit, one capitalised theme and one lower-case keyword.
TEST(Vocab, LanguagesSayTheirOwnWords) {
  LanguageGuard guard;
  struct Expect {
    Language lang;
    const char* venusTrineMoon;
    const char* sunOppositionNode;
    const char* stability;
    const char* emotion;
  };
  const Expect kExpect[] = {
      {Language::ES, "Venus trígono Luna natal", "Sol oposición Nodo verdadero natal", "Estabilidad", "emoción"},
      {Language::FR, "Vénus trigone Lune natale", "Soleil opposition Nœud vrai natal", "Stabilité", "émotion"},
      {Language::DE, "Venus Trigon Radix-Mond", "Sonne Opposition Radix-Mondknoten", "Stabilität", "Gefühl"},
      {Language::IT, "Venere trigono Luna radix", "Sole opposizione Nodo vero radix", "Stabilità", "emozione"},
      {Language::PT, "Vênus trígono Lua natal", "Sol oposição Nodo verdadeiro natal", "Estabilidade", "emoção"},
      {Language::P2, "Vénus trígono Lua natal", "Sol oposição Nodo verdadeiro natal", "Estabilidade", "emoção"},
      {Language::NL, "Venus driehoek radix-Maan", "Zon oppositie radix-Maansknoop", "Stabiliteit", "emotie"},
      {Language::CA, "Venus trígon Lluna natal", "Sol oposició Node vertader natal", "Estabilitat", "emoció"},
      {Language::CAV, "Venus trígon Lluna natal", "Sol oposició Node verdader natal", "Estabilitat", "emoció"},
      {Language::PL, "Wenus trygon natalny Księżyc", "Słońce opozycja natalny Węzeł", "Stabilność", "emocje"},
      {Language::RU, "Венера трин нат. Луна", "Солнце оппозиция нат. Узел", "Стабильность", "эмоции"},
      {Language::CS, "Venuše trigon natální Měsíc", "Slunce opozice natální Severní uzel", "Stabilita", "emoce"},
      {Language::SK, "Venuša trigón natálny Mesiac", "Slnko opozícia natálny Severný uzol", "Stabilita", "emócie"},
      {Language::SI, "Venera trigon natalna Luna", "Sonce opozicija natalni Severni vozel", "Stabilnost", "čustva"},
      {Language::BS, "Venera trigon natalni Mjesec", "Sunce opozicija natalni Sjeverni čvor", "Stabilnost", "emocije"},
      {Language::DA, "Venus trigon radix-Måne", "Sol opposition radix-Måneknude", "Stabilitet", "følelser"},
      {Language::NB, "Venus trigon radix-Måne", "Sol opposisjon radix-Måneknute", "Stabilitet", "følelser"},
      {Language::SV, "Venus trigon radix-Måne", "Sol opposition radix-Månnod", "Stabilitet", "känslor"},
      {Language::FI, "Venus trigoni radix-Kuu", "Aurinko oppositio radix-Kuunsolmu", "Vakaus", "tunteet"},
      {Language::HU, "Vénusz trigon radix Hold", "Nap szembenállás radix Holdcsomó", "Stabilitás", "érzelmek"},
      {Language::TR, "Venüs üçgen natal Ay", "Güneş karşıtlık natal Ay Düğümü", "İstikrar", "duygu"},
      {Language::AZ, "Venera trin natal Ay", "Günəş opozisiya natal Ay düyünü", "Sabitlik", "duyğu"},
      {Language::KK, "Шолпан трин наталдық Ай", "Күн оппозиция наталдық Ай түйіні", "Тұрақтылық", "сезім"},
      {Language::UK, "Венера тригон нат. Місяць", "Сонце опозиція нат. Вузол", "Стабільність", "емоції"},
      {Language::BE, "Венера трын нат. Месяц", "Сонца апазіцыя нат. Вузел", "Стабільнасць", "эмоцыі"},
      {Language::BG, "Венера тригон нат. Луна", "Слънце опозиция нат. Възел", "Стабилност", "емоции"},
      {Language::RO, "Venus trigon Lună natală", "Soare opoziție Nodul Nord natal", "Stabilitate", "emoție"},
      {Language::ID, "Venus trigon Bulan natal", "Matahari oposisi Simpul Utara natal", "Stabilitas", "emosi"},
      {Language::LT, "Venera trigonas nat. Mėnulis", "Saulė opozicija nat. Mazgas", "Stabilumas", "emocijos"},
      {Language::VI, "Sao Kim tam hợp Mặt trăng gốc", "Mặt trời đối Nút Bắc gốc", "Ổn định", "cảm xúc"},
      {Language::HE, "נוגה במשולש לירח הלידה", "שמש בניגוד לראש הדרקון הנטאלי", "יציבות", "רגש"},
      {Language::AR, "الزهرة في تثليث مع القمر الولادي", "الشمس في مقابلة مع العقدة الولادية", "الاستقرار", "العاطفة"},
      {Language::FA, "زهره در تثلیث با ماه زایچه", "خورشید در مقابله با گره شمالی زایچه", "ثبات", "احساس"},
  };
  for (const Expect& e : kExpect) {
    I18N.setLanguage(e.lang);
    ASSERT_TRUE(vocab::translated());
    char out[80];
    vocab::transitName("venus", "trine", "moon", "Venus Trine Natal Moon", out, sizeof(out));
    EXPECT_STREQ(out, e.venusTrineMoon);
    vocab::transitName("sun", "opposition", "true_node", "Sun Opposition Natal True Node", out, sizeof(out));
    EXPECT_STREQ(out, e.sunOppositionNode);
    EXPECT_TRUE(vocab::word("Stability", out, sizeof(out)));
    EXPECT_STREQ(out, e.stability);
    EXPECT_TRUE(vocab::word("emotion", out, sizeof(out)));
    EXPECT_STREQ(out, e.emotion);
  }
}
