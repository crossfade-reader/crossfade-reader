#pragma once

#include <cstdint>

// Word Search themes, in flash. Each puzzle takes a random handful of words
// from one theme, so a theme gives many different puzzles. Words are upper
// case A-Z, 3 to 12 letters (the longest that fits the biggest grid); the
// generator skips any longer than the chosen grid.
namespace apps::wordsearch {

struct Theme {
  const char* name;  // English; shown as is (the word lists are English too)
  const char* const* words;
  uint8_t count;
};

namespace themes {

constexpr const char* kOcean[] = {"WHALE",  "CORAL", "TIDE",    "SHARK",   "OCTOPUS", "SEAWEED",  "LOBSTER", "OYSTER",
                                  "SQUID",  "REEF",  "DOLPHIN", "CURRENT", "LAGOON",  "PLANKTON", "MARLIN",  "STARFISH",
                                  "URCHIN", "KELP",  "SEAL",    "TURTLE",  "WAVE",    "ANCHOR",   "HARBOR",  "SALT"};
constexpr const char* kGarden[] = {"TULIP",    "ROSE",    "DAISY",   "FERN",  "HEDGE", "SPADE",    "TROWEL", "COMPOST",
                                   "SEEDLING", "BLOSSOM", "IVY",     "LILAC", "PANSY", "WEED",     "SHED",   "BENCH",
                                   "POTTING",  "BULB",    "ORCHARD", "HOSE",  "PRUNE", "MARIGOLD", "THYME",  "WORM"};
constexpr const char* kKitchen[] = {"KETTLE",  "SPOON", "WHISK", "LADLE",   "OVEN",   "TOASTER", "SKILLET", "COLANDER",
                                    "GRATER",  "APRON", "KNIFE", "TEAPOT",  "PANTRY", "SAUCER",  "RECIPE",  "BLENDER",
                                    "CUTLERY", "SIEVE", "TONGS", "PLATTER", "MUG",    "STOVE",   "FORK",    "BOWL"};
constexpr const char* kWeather[] = {"RAIN",     "THUNDER",  "DRIZZLE", "CLOUD", "FROST",    "BREEZE",
                                    "HAIL",     "SUNSHINE", "MIST",    "FOG",   "TORNADO",  "MONSOON",
                                    "SLEET",    "RAINBOW",  "GALE",    "HUMID", "BLIZZARD", "DEW",
                                    "FORECAST", "STORM",    "SNOW",    "CLEAR", "WIND",     "CHILL"};
constexpr const char* kBooks[] = {"NOVEL",    "CHAPTER", "AUTHOR", "PREFACE", "SPINE",    "INDEX",
                                  "POETRY",   "LIBRARY", "PAGE",   "PLOT",    "SEQUEL",   "HERO",
                                  "VILLAIN",  "MYSTERY", "SONNET", "FABLE",   "EPILOGUE", "PROSE",
                                  "BOOKMARK", "READER",  "STORY",  "EDITOR",  "VERSE",    "TITLE"};
constexpr const char* kSpace[] = {"PLANET", "COMET",     "GALAXY",  "NEBULA",  "ORBIT",     "ROCKET",
                                  "METEOR", "ASTEROID",  "MOON",    "ECLIPSE", "SATURN",    "MARS",
                                  "VENUS",  "COSMOS",    "STAR",    "QUASAR",  "TELESCOPE", "ZENITH",
                                  "CRATER", "ASTRONAUT", "JUPITER", "PULSAR",  "SOLAR",     "LUNAR"};
constexpr const char* kMusic[] = {"PIANO",  "VIOLIN", "TRUMPET",  "CELLO", "FLUTE", "DRUM",   "GUITAR", "HARP",
                                  "MELODY", "RHYTHM", "CHORD",    "TEMPO", "OPERA", "SONATA", "BALLAD", "CHOIR",
                                  "TENOR",  "ORGAN",  "CLARINET", "OBOE",  "BANJO", "TUBA",   "LUTE",   "ANTHEM"};
constexpr const char* kTrees[] = {"OAK",   "MAPLE", "BIRCH",    "WILLOW",   "CEDAR",  "PINE",  "SPRUCE",  "ASH",
                                  "ELM",   "BEECH", "POPLAR",   "CHESTNUT", "HOLLY",  "LARCH", "REDWOOD", "SYCAMORE",
                                  "ALDER", "HAZEL", "MAGNOLIA", "CYPRESS",  "LINDEN", "ROWAN", "YEW",     "ACORN"};
constexpr const char* kBirds[] = {"ROBIN",  "SPARROW", "EAGLE",   "HERON",  "FINCH", "OWL",    "WREN",     "PELICAN",
                                  "PARROT", "FALCON",  "SWALLOW", "PIGEON", "CRANE", "MAGPIE", "RAVEN",    "STARLING",
                                  "PUFFIN", "OSPREY",  "HAWK",    "THRUSH", "GOOSE", "SWAN",   "CARDINAL", "LARK"};
constexpr const char* kFruit[] = {"APPLE",  "BANANA", "CHERRY", "GRAPE",   "LEMON",     "MANGO",
                                  "PEACH",  "PEAR",   "PLUM",   "APRICOT", "MELON",     "PAPAYA",
                                  "QUINCE", "FIG",    "KIWI",   "LIME",    "GUAVA",     "DATE",
                                  "ORANGE", "RAISIN", "BERRY",  "COCONUT", "TANGERINE", "PERSIMMON"};
constexpr const char* kTravel[] = {"PASSPORT", "LUGGAGE",  "TICKET",  "JOURNEY", "VOYAGE",  "MAP",
                                   "HOTEL",    "SUITCASE", "AIRPORT", "TRAIN",   "CRUISE",  "COMPASS",
                                   "TOURIST",  "BORDER",   "VISA",    "ROUTE",   "HOSTEL",  "BACKPACK",
                                   "SOUVENIR", "GUIDE",    "FERRY",   "STATION", "ARRIVAL", "DEPART"};
constexpr const char* kCastle[] = {"MOAT",   "TOWER", "KNIGHT", "DRAGON",  "THRONE", "CROWN",  "BANNER",  "ARMOR",
                                   "SHIELD", "SWORD", "TURRET", "DUNGEON", "KEEP",   "LANCE",  "QUEEN",   "KING",
                                   "JESTER", "FEAST", "GATE",   "BRIDGE",  "SQUIRE", "CASTLE", "RAMPART", "HERALD"};
constexpr const char* kFarm[] = {"BARN",    "TRACTOR", "HAY",     "CHICKEN", "GOAT",    "SHEEP",  "PIG",    "COW",
                                 "PLOW",    "FIELD",   "HARVEST", "SILO",    "ORCHARD", "STABLE", "FENCE",  "PASTURE",
                                 "ROOSTER", "DUCK",    "HORSE",   "WHEAT",   "CORN",    "MEADOW", "DONKEY", "FARMER"};
constexpr const char* kWinter[] = {"SNOW",   "SLED",     "MITTEN",  "SCARF",    "ICICLE",  "IGLOO",
                                   "SKATE",  "FROST",    "COCOA",   "FIRESIDE", "BLANKET", "SNOWMAN",
                                   "SKI",    "PINE",     "CHILL",   "FLURRY",   "BOOTS",   "SWEATER",
                                   "HEARTH", "TOBOGGAN", "GLACIER", "WOOL",     "SLEIGH",  "DECEMBER"};
constexpr const char* kSports[] = {"SOCCER",  "TENNIS",  "GOLF",     "HOCKEY",   "RUGBY",   "CRICKET",
                                   "ROWING",  "BOXING",  "FENCING",  "ARCHERY",  "SKIING",  "SURFING",
                                   "CYCLING", "DIVING",  "KARATE",   "BASEBALL", "SPRINT",  "RELAY",
                                   "JAVELIN", "HURDLES", "MARATHON", "REFEREE",  "STADIUM", "TROPHY"};
constexpr const char* kBody[] = {"HEART",  "LUNG",  "ELBOW",   "KNEE",  "ANKLE",  "WRIST",   "SHOULDER", "SPINE",
                                 "SKULL",  "THUMB", "FINGER",  "CHIN",  "CHEEK",  "EYEBROW", "MUSCLE",   "TENDON",
                                 "KIDNEY", "LIVER", "STOMACH", "BRAIN", "THROAT", "NOSTRIL", "HEEL",     "PALM"};
constexpr const char* kColors[] = {"CRIMSON", "SCARLET", "AMBER",    "IVORY",   "INDIGO",    "VIOLET",
                                   "TEAL",    "OLIVE",   "MAROON",   "COBALT",  "TURQUOISE", "SAFFRON",
                                   "LILAC",   "BEIGE",   "CORAL",    "MAGENTA", "OCHRE",     "SEPIA",
                                   "AZURE",   "EMERALD", "CHARCOAL", "SILVER",  "GOLDEN",    "RUSSET"};
constexpr const char* kTools[] = {"HAMMER",  "WRENCH", "CHISEL", "SAW",   "DRILL",  "PLIERS", "LEVEL",   "MALLET",
                                  "SANDER",  "CLAMP",  "VICE",   "RULER", "TROWEL", "SHOVEL", "RAKE",    "AXE",
                                  "HATCHET", "SCREW",  "BOLT",   "NAIL",  "LADDER", "PULLEY", "CROWBAR", "FILE"};
constexpr const char* kBakery[] = {"BREAD",    "CROISSANT", "BAGEL", "MUFFIN", "SCONE",   "PASTRY",
                                   "DOUGH",    "YEAST",     "FLOUR", "OVEN",   "CRUST",   "BRIOCHE",
                                   "PRETZEL",  "COOKIE",    "TART",  "ECLAIR", "BUTTER",  "SUGAR",
                                   "BAGUETTE", "LOAF",      "ROLL",  "DONUT",  "STRUDEL", "CAKE"};
constexpr const char* kInsects[] = {"BEETLE",  "ANT",     "BEE",       "WASP",        "MOTH",    "CRICKET",
                                    "LADYBUG", "FIREFLY", "HORNET",    "MANTIS",      "TERMITE", "APHID",
                                    "LOCUST",  "CICADA",  "WEEVIL",    "DRAGONFLY",   "GNAT",    "FLEA",
                                    "MIDGE",   "EARWIG",  "BUTTERFLY", "CATERPILLAR", "SCARAB",  "HONEYBEE"};

}  // namespace themes

#define WS_THEME(name, list) \
  Theme { name, themes::list, static_cast<uint8_t>(sizeof(themes::list) / sizeof(themes::list[0])) }

constexpr Theme kThemes[] = {
    WS_THEME("Ocean", kOcean),     WS_THEME("Garden", kGarden),   WS_THEME("Kitchen", kKitchen),
    WS_THEME("Weather", kWeather), WS_THEME("Books", kBooks),     WS_THEME("Space", kSpace),
    WS_THEME("Music", kMusic),     WS_THEME("Trees", kTrees),     WS_THEME("Birds", kBirds),
    WS_THEME("Fruit", kFruit),     WS_THEME("Travel", kTravel),   WS_THEME("Castle", kCastle),
    WS_THEME("Farm", kFarm),       WS_THEME("Winter", kWinter),   WS_THEME("Sports", kSports),
    WS_THEME("Body", kBody),       WS_THEME("Colors", kColors),   WS_THEME("Tools", kTools),
    WS_THEME("Bakery", kBakery),   WS_THEME("Insects", kInsects),
};
#undef WS_THEME

constexpr int kThemeCount = sizeof(kThemes) / sizeof(kThemes[0]);

}  // namespace apps::wordsearch
