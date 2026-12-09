#include "star_core/star_catalog.hpp"

#include <cmath>

namespace star_core {

const std::vector<CatalogStar>& get_bright_star_catalog() {
    static const std::vector<CatalogStar> kStars = {
        // 0-5: 獨立導航亮星與極星
        {"Polaris", {2.5303, 89.2641}, 1.97f, 0.60f},     // 0
        {"Arcturus", {14.2610, 19.1824}, -0.05f, 1.23f},  // 1
        {"Canopus", {6.3992, -52.6957}, -0.74f, 0.15f},   // 2
        {"Achernar", {1.6286, -57.2368}, 0.46f, -0.16f},  // 3
        {"Fomalhaut", {22.9608, -29.6222}, 1.16f, 0.09f}, // 4
        {"Procyon", {7.6550, 5.2250}, 0.34f, 0.42f},      // 5

        // 6-12: 獵戶座 Orion
        {"Betelgeuse", {5.9195, 7.4071}, 0.42f, 1.85f},   // 6
        {"Rigel", {5.2423, -8.2016}, 0.13f, -0.03f},      // 7
        {"Bellatrix", {5.4188, 6.3497}, 1.64f, -0.22f},   // 8
        {"Saiph", {5.7959, -9.6696}, 2.09f, -0.17f},      // 9
        {"Alnitak", {5.6793, -1.9426}, 1.77f, -0.21f},    // 10
        {"Alnilam", {5.6036, -1.2019}, 1.69f, -0.18f},    // 11
        {"Mintaka", {5.5334, -0.2991}, 2.23f, -0.22f},    // 12

        // 13-17: 大犬座 Canis Major
        {"Sirius", {6.7525, -16.7161}, -1.46f, 0.00f},    // 13
        {"Adhara", {6.9771, -28.9721}, 1.50f, -0.21f},    // 14
        {"Wezen", {7.1399, -26.3932}, 1.83f, 0.67f},      // 15
        {"Mirzam", {6.3783, -17.9559}, 1.98f, -0.23f},    // 16
        {"Aludra", {7.4016, -29.3031}, 2.45f, -0.08f},    // 17

        // 18-22: 金牛座 Taurus & 御夫座 Auriga (Capella)
        {"Aldebaran", {4.5987, 16.5093}, 0.86f, 1.54f},   // 18
        {"Elnath", {5.4382, 28.6074}, 1.65f, -0.13f},     // 19
        {"Alcyone", {3.7914, 24.1051}, 2.87f, -0.09f},    // 20 (昴宿六)
        {"Zeta Tau", {5.6274, 21.1425}, 3.00f, -0.19f},   // 21
        {"Capella", {5.2781, 45.9980}, 0.08f, 0.80f},     // 22

        // 23-26: 雙子座 Gemini
        {"Pollux", {7.7553, 28.0262}, 1.14f, 1.00f},      // 23
        {"Castor", {7.5767, 31.8883}, 1.58f, 0.03f},      // 24
        {"Alhena", {6.6285, 16.3993}, 1.93f, 0.00f},      // 25
        {"Wasat", {7.3355, 21.9823}, 3.53f, 0.34f},       // 26

        // 27-33: 大熊座 Ursa Major (北斗七星)
        {"Dubhe", {11.0621, 61.7510}, 1.79f, 1.07f},      // 27
        {"Merak", {11.0307, 56.3824}, 2.37f, -0.02f},     // 28
        {"Phecda", {11.8972, 53.6948}, 2.44f, 0.00f},     // 29
        {"Megrez", {12.2571, 57.0326}, 3.31f, 0.08f},     // 30
        {"Alioth", {12.9005, 55.9598}, 1.77f, -0.02f},    // 31
        {"Mizar", {13.3988, 54.9254}, 2.27f, 0.02f},      // 32
        {"Alkaid", {13.7923, 49.3133}, 1.86f, -0.19f},    // 33

        // 34-38: 仙后座 Cassiopeia (W 字形)
        {"Caph", {0.1529, 59.1498}, 2.27f, 0.34f},        // 34
        {"Schedar", {0.6751, 56.5373}, 2.23f, 1.17f},     // 35
        {"Gamma Cas", {0.9451, 60.7167}, 2.47f, -0.15f},  // 36
        {"Ruchbah", {1.4303, 60.2353}, 2.68f, 0.13f},     // 37
        {"Segin", {1.9066, 63.6701}, 3.38f, -0.15f},      // 38

        // 39-43: 天鵝座 Cygnus (北十字)
        {"Deneb", {20.6905, 45.2803}, 1.25f, 0.09f},      // 39
        {"Sadr", {20.3705, 40.2567}, 2.20f, 0.68f},       // 40
        {"Albireo", {19.5126, 27.9597}, 3.08f, 1.13f},    // 41
        {"Gienah Cyg", {20.7702, 33.9703}, 2.46f, 1.02f}, // 42
        {"Delta Cyg", {19.7496, 45.1308}, 2.87f, -0.03f}, // 43

        // 44-49: 天琴座 Lyra & 天鷹座 Aquila (夏季大三角另兩角)
        {"Vega", {18.6156, 38.7837}, 0.03f, 0.00f},       // 44
        {"Sheliak", {18.8347, 33.3627}, 3.45f, 0.00f},    // 45
        {"Sulafat", {18.9824, 32.6896}, 3.24f, -0.05f},   // 46
        {"Altair", {19.8464, 8.8683}, 0.76f, 0.22f},      // 47
        {"Tarazed", {19.7710, 10.6133}, 2.72f, 1.52f},    // 48
        {"Alshain", {19.9219, 6.4068}, 3.71f, 0.86f},     // 49

        // 50-56: 天蠍座 Scorpius
        {"Antares", {16.4901, -26.4320}, 0.96f, 1.83f},   // 50
        {"Dschubba", {16.0056, -22.6217}, 2.32f, -0.12f}, // 51
        {"Acrab", {16.0906, -19.8055}, 2.62f, -0.07f},    // 52
        {"Epsilon Sco", {16.8361, -34.2932}, 2.29f, 1.15f},// 53
        {"Sargas", {17.6220, -42.9978}, 1.87f, 0.40f},    // 54
        {"Shaula", {17.5601, -37.1038}, 1.63f, -0.22f},   // 55
        {"Alniyat", {16.3532, -25.5928}, 2.89f, -0.13f},  // 56

        // 57-60: 獅子座 Leo & 室女座 Spica
        {"Regulus", {10.1395, 11.9672}, 1.35f, -0.11f},   // 57
        {"Denebola", {11.8177, 14.5721}, 2.14f, 0.09f},   // 58
        {"Algieba", {10.3329, 19.8415}, 2.08f, 1.15f},    // 59
        {"Spica", {13.4199, -11.1614}, 0.97f, -0.23f},    // 60

        // 61-64: 南十字座 Crux
        {"Acrux", {12.4433, -63.0991}, 0.76f, -0.24f},    // 61
        {"Mimosa", {12.7953, -59.6888}, 1.25f, -0.23f},   // 62
        {"Gacrux", {12.5194, -57.1132}, 1.63f, 1.59f},    // 63
        {"Imai", {12.2524, -58.7489}, 2.80f, -0.19f},     // 64

        // 65-88: 補齊北天/南天二至三等主要導航亮星
        {"Alderamin", {21.3096, 62.5856}, 2.45f, 0.22f},  // 65 (仙王座)
        {"Alpheratz", {0.1398, 29.0904}, 2.07f, -0.11f},  // 66 (仙女座)
        {"Mirach", {1.1622, 35.6206}, 2.07f, 1.58f},      // 67 (仙女座)
        {"Almach", {2.0650, 42.3297}, 2.10f, 1.20f},      // 68 (仙女座)
        {"Mirfak", {3.4054, 49.8612}, 1.79f, 0.48f},      // 69 (英仙座)
        {"Algol", {3.1361, 40.9556}, 2.09f, -0.05f},      // 70 (英仙座)
        {"Hamal", {2.1196, 23.4624}, 2.01f, 1.15f},       // 71 (白羊座)
        {"Diphda", {0.7265, -17.9866}, 2.04f, 1.02f},     // 72 (鯨魚座)
        {"Alphard", {9.4598, -8.6586}, 1.99f, 1.44f},     // 73 (長蛇座)
        {"Alphecca", {15.5781, 26.7147}, 2.22f, -0.02f},  // 74 (北冕座)
        {"Rasalhague", {17.5822, 12.5600}, 2.08f, 0.15f}, // 75 (蛇夫座)
        {"Kaus Australis", {18.4029, -34.3846}, 1.79f, -0.03f}, // 76 (人馬座)
        {"Nunki", {18.9211, -26.2967}, 2.05f, -0.22f},    // 77 (人馬座)
        {"Peacock", {20.4275, -56.7351}, 1.94f, -0.20f},  // 78 (孔雀座)
        {"Alnair", {22.1372, -46.9610}, 1.73f, -0.13f},   // 79 (天鶴座)
        {"Markab", {23.0793, 15.2053}, 2.49f, -0.04f},    // 80 (飛馬座)
        {"Enif", {21.7364, 9.8750}, 2.38f, 1.52f},        // 81 (飛馬座)
        {"Rigil Kentaurus", {14.6601, -60.8340}, -0.01f, 0.71f}, // 82 (南門二)
        {"Hadar", {14.0637, -60.3730}, 0.61f, -0.23f},    // 83 (馬腹一)
        {"Miaplacidus", {9.2200, -69.7172}, 1.67f, 0.00f},// 84 (南船座)
        {"Avior", {8.3752, -59.5095}, 1.86f, 1.28f},      // 85
        {"Alsephina", {8.7451, -54.7088}, 1.93f, 0.04f},  // 86
        {"Menkalinan", {5.9921, 44.9474}, 1.90f, 0.03f},  // 87 (御夫座)
        {"Elnath B", {5.4382, 28.6074}, 1.65f, -0.13f},   // 88
    };
    return kStars;
}

const std::vector<ConstellationDef>& get_constellations() {
    static const std::vector<ConstellationDef> kConstellations = {
        {"Orion", {{6, 8}, {8, 12}, {12, 7}, {7, 9}, {9, 10}, {10, 6}, {12, 11}, {11, 10}}},
        {"Canis Major", {{13, 16}, {13, 15}, {15, 14}, {15, 17}}},
        {"Taurus", {{18, 21}, {18, 19}, {18, 20}}},
        {"Gemini", {{24, 23}, {23, 26}, {26, 25}}},
        {"Ursa Major", {{27, 28}, {28, 29}, {29, 30}, {30, 27}, {30, 31}, {31, 32}, {32, 33}}},
        {"Cassiopeia", {{34, 35}, {35, 36}, {36, 37}, {37, 38}}},
        {"Cygnus", {{39, 40}, {40, 41}, {43, 40}, {40, 42}}},
        {"Lyra", {{44, 45}, {45, 46}, {46, 44}}},
        {"Aquila", {{48, 47}, {47, 49}}},
        {"Scorpius", {{52, 51}, {51, 56}, {56, 50}, {50, 53}, {53, 54}, {54, 55}}},
        {"Leo", {{57, 59}, {59, 58}, {58, 57}}},
        {"Crux", {{63, 61}, {64, 62}}},
        {"Andromeda", {{66, 67}, {67, 68}}},
        {"Perseus", {{69, 70}}},
        {"Centaurus", {{83, 82}}},
    };
    return kConstellations;
}

const std::vector<DeepSkyObject>& get_deep_sky_objects() {
    static const std::vector<DeepSkyObject> kDso = {
        {"M31", "Andromeda Galaxy", "Galaxy", {0.7123, 41.2688}, 3.44f, 178.0f, "Nearest major spiral galaxy (~2.54M ly)."},
        {"M42", "Orion Nebula", "Nebula", {5.5881, -5.3911}, 4.00f, 65.0f, "Brightest diffuse emission nebula visible to naked eye."},
        {"M45", "Pleiades", "Open Cluster", {3.7900, 24.1167}, 1.60f, 110.0f, "Seven Sisters open star cluster in Taurus."},
        {"M1", "Crab Nebula", "Nebula", {5.5755, 22.0145}, 8.40f, 6.0f, "Supernova remnant from 1054 AD in Taurus."},
        {"M8", "Lagoon Nebula", "Nebula", {18.0600, -24.3867}, 6.00f, 90.0f, "Giant emission nebula near Galactic Center in Sagittarius."},
        {"M20", "Trifid Nebula", "Nebula", {18.0433, -23.0300}, 6.30f, 28.0f, "Emission/reflection nebula in Sagittarius."},
        {"M22", "Sagittarius Cluster", "Globular Cluster", {18.6067, -23.9047}, 5.10f, 32.0f, "One of the brightest globular clusters in the sky."},
        {"M13", "Hercules Globular", "Globular Cluster", {16.6950, 36.4614}, 5.80f, 20.0f, "Great Globular Cluster in Hercules."},
        {"M57", "Ring Nebula", "Nebula", {18.8931, 33.0292}, 8.80f, 1.4f, "Planetary nebula in Lyra."},
        {"M27", "Dumbbell Nebula", "Nebula", {19.9934, 22.7211}, 7.50f, 8.0f, "Bright planetary nebula in Vulpecula."},
        {"M44", "Beehive Cluster", "Open Cluster", {8.6733, 19.6667}, 3.70f, 95.0f, "Praesepe open cluster in Cancer."},
        {"M51", "Whirlpool Galaxy", "Galaxy", {13.4980, 47.1953}, 8.40f, 11.0f, "Classic grand-design spiral galaxy in Canes Venatici."},
        {"M104", "Sombrero Galaxy", "Galaxy", {12.6665, -11.6231}, 8.00f, 9.0f, "Edge-on spiral galaxy in Virgo."},
        {"NGC 7000", "North America Nebula", "Nebula", {20.9883, 44.3300}, 4.00f, 120.0f, "Large emission nebula near Deneb in Cygnus."},
        {"NGC 5139", "Omega Centauri", "Globular Cluster", {13.4467, -47.4794}, 3.90f, 36.0f, "Largest and brightest globular cluster in the Milky Way."},
        {"PGC 17223", "Large Magellanic Cloud", "Galaxy", {5.3933, -69.7561}, 0.90f, 650.0f, "Satellite galaxy of the Milky Way (Southern Sky)."},
    };
    return kDso;
}

const std::vector<CatalogStar>& get_background_stars() {
    static const std::vector<CatalogStar> kBgStars = []() {
        std::vector<CatalogStar> bg;
        bg.reserve(1100);
        // 確定性 LCG 生成器，確保跨平台星場一致
        unsigned int seed = 20261207u;
        auto next_u01 = [&seed]() -> double {
            seed = seed * 1664525u + 1013904223u;
            return static_cast<double>(seed & 0x00FFFFFFu) / static_cast<double>(0x01000000u);
        };

        // 1. 700 顆集中於銀道帶 (|b| < 16°) 的密集星點，自然形成銀河繁星感
        for (int i = 0; i < 700; ++i) {
            const double l = next_u01() * 360.0;
            // 雙重平均近似常態分布集中於銀緯 0°
            const double b = (next_u01() + next_u01() - 1.0) * 16.0;
            const EquatorialCoord eq = galactic_to_equatorial(l, b);
            const float mag = 3.6f + static_cast<float>(next_u01()) * 2.4f;
            const float bv = -0.15f + static_cast<float>(next_u01()) * 1.4f;
            bg.push_back({"", eq, mag, bv});
        }

        // 2. 400 顆均勻分布全天球 (sin(dec) 均勻取樣避免兩極過度密集)
        for (int i = 0; i < 400; ++i) {
            const double ra = next_u01() * 24.0;
            const double sin_dec = next_u01() * 2.0 - 1.0;
            const double dec = std::asin(sin_dec) * (180.0 / 3.14159265358979323846);
            const float mag = 3.4f + static_cast<float>(next_u01()) * 2.3f;
            const float bv = -0.20f + static_cast<float>(next_u01()) * 1.6f;
            bg.push_back({"", {ra, dec}, mag, bv});
        }
        return bg;
    }();
    return kBgStars;
}

}  // namespace star_core
