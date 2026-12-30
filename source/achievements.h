/* Local achievements (achievements.ini next to launcher.ini), shared by the
 * launcher (C) and the runtime (C++, pc_services.cpp). LGPL-2.1-or-later.
 *
 * [achievements] unlock<i> = unlock time (Unix seconds), 0 = locked.
 * [progress] race_seconds (active race time, pause excluded), finishes,
 * wins (one-player races), modes (bit set per mode finished, RR_MODE_*),
 * active_race_ms (the first 5 minutes, kept from the first version).
 * Help: up to two lines of at most 26 characters (the game's menu box). */
#ifndef RR_ACHIEVEMENTS_H
#define RR_ACHIEVEMENTS_H
enum {RR_MODE_JAILBREAK=1,RR_MODE_FIVEO=2,RR_MODE_SIDECAR=4,RR_MODE_SKULL=8,RR_MODE_COPS=16,RR_MODE_TRIAL=32,
      RR_MODE_SOLO=RR_MODE_JAILBREAK|RR_MODE_FIVEO|RR_MODE_SIDECAR|RR_MODE_TRIAL};
/* Progress shown beside an achievement: counter key in [progress] and goal. */
enum {RR_P_NONE,RR_P_FINISHES,RR_P_WINS,RR_P_HOURS,RR_P_MODES};
/* points: shown as "(N)" beside the name; 0 = none. New achievements go at the END (the
 * ini keys unlock<i> are by position). event: its name in the list on RecompLauncher
 * (recomp_launcher.cpp); never change one. */
typedef struct RrAchievement {const char*name,*help;int progress,goal,points;const char*event;} RrAchievement;
static const RrAchievement rr_achievements[]={
    {"First ride","Start a race in Enhanced.",RR_P_NONE,0,0,"first_ride"},
    {"Road regular","Ride 5 active minutes.\nPausing does not count.",RR_P_NONE,0,0,"ride_5_minutes"},
    {"Personal touch","Save a rider name in\nthe game's PC menu.",RR_P_NONE,0,0,"rider_named"},
    {"Across the line","Finish a race.\nAny mode.",RR_P_FINISHES,1,0,"finish_1"},
    {"Regular racer","Finish 10 races.\nAny mode.",RR_P_FINISHES,10,0,"finish_10"},
    {"Road veteran","Finish 50 races.\nAny mode.",RR_P_FINISHES,50,0,"finish_50"},
    {"Podium finish","Finish in the top three.\nOne-player races.",RR_P_NONE,0,0,"podium"},
    {"Winner","Win a race.\nOne-player races.",RR_P_WINS,1,0,"win_1"},
    {"Hat trick","Win 3 races.\nOne-player races.",RR_P_WINS,3,0,"win_3"},
    {"King of the road","Win 10 races.\nOne-player races.",RR_P_WINS,10,0,"win_10"},
    {"Jail breaker","Finish a Jail Break race.",RR_P_NONE,0,0,"mode_jailbreak"},
    {"On patrol","Finish a Five-O race.",RR_P_NONE,0,0,"mode_fiveo"},
    {"Sidecar crew","Finish a Side Car race.",RR_P_NONE,0,0,"mode_sidecar"},
    {"Against the clock","Finish a Time Trial.",RR_P_NONE,0,0,"mode_trial"},
    {"All-rounder","Finish Jail Break, Five-O,\nSide Car and Time Trial.",RR_P_MODES,4,0,"all_modes"},
    {"Skull to skull","Finish a Skull-to-Skull\nrace (multiplayer).",RR_P_NONE,0,0,"mode_skull"},
    {"Cops and robbers","Finish Cops & Robbers\n(multiplayer).",RR_P_NONE,0,0,"mode_cops"},
    {"Couch rivals","Finish a two-player\nsplit-screen race.",RR_P_NONE,0,0,"two_player"},
    {"Long haul","Ride 1 hour in races.\nPausing does not count.",RR_P_HOURS,1,0,"ride_1_hour"},
    {"Iron butt","Ride 5 hours in races.\nPausing does not count.",RR_P_HOURS,5,0,"ride_5_hours"},
    {"Lieutenant","Reach Lieutenant in a\nsaved Jail Break career.",RR_P_NONE,0,0,"jb_lieutenant"},
    {"Captain","Reach Captain in a\nsaved Jail Break career.",RR_P_NONE,0,0,"jb_captain"},
    {"Jail Break legend","All 9 qualifications in a\nsaved Jail Break career.",RR_P_NONE,0,0,"jb_all_qualified"},
    {"Sergeant","Reach Sergeant in a\nsaved Five-O career.",RR_P_NONE,0,0,"fiveo_sergeant"},
    {"Smooth operator","Race at 120 FPS.\nDisplay > Frame rate.",RR_P_NONE,0,0,"fps_120"},
    {"Wide open road","Race in 16:9 or 21:9.\nDisplay > Aspect ratio.",RR_P_NONE,0,0,"widescreen"},
    /* 1.2.8 (owner, 3 Dec 2026) */
    {"Nice Guys Finish First","Win a Captain Jail Break\nrace without attacking.",RR_P_NONE,0,25,"nice_guys"},
    {"Five-Finger Discount","Steal a weapon.",RR_P_NONE,0,5,"steal_weapon"},
    {"Down for the Count","Make your first KO.",RR_P_NONE,0,5,"first_ko"},
    {"The Collector","Have all 9 weapons in\nyour inventory.",RR_P_NONE,0,25,"all_weapons"},
    {"Off to a Flying Start","Fall off in the first 10\nseconds of a race.",RR_P_NONE,0,5,"flying_start"},
    {"Parking's Over","Clear all beats on\nMeter Maid rank (Five-O).",RR_P_NONE,0,5,"fiveo_meter_maid"},
    {"Highway Hero","Clear all beats on\nPatrolman rank (Five-O).",RR_P_NONE,0,10,"fiveo_patrolman"}};
enum {RR_ACH_COUNT=(int)(sizeof rr_achievements/sizeof rr_achievements[0])};
/* Achievement ids used by the runtime. */
enum {RR_A_FIRST_RIDE,RR_A_REGULAR,RR_A_NAME,RR_A_FINISH1,RR_A_FINISH10,RR_A_FINISH50,RR_A_PODIUM,RR_A_WIN1,RR_A_WIN3,RR_A_WIN10,
      RR_A_JAILBREAK,RR_A_FIVEO,RR_A_SIDECAR,RR_A_TRIAL,RR_A_ALL_MODES,RR_A_SKULL,RR_A_COPS,RR_A_TWO_PLAYER,RR_A_HOUR1,RR_A_HOUR5,
      RR_A_LIEUTENANT,RR_A_CAPTAIN,RR_A_ALL_QUALIFIED,RR_A_SERGEANT,RR_A_FPS120,RR_A_WIDE,
      RR_A_NICE_GUYS,RR_A_STEAL,RR_A_FIRST_KO,RR_A_COLLECTOR,RR_A_FLYING_START,RR_A_METER_MAID,RR_A_PATROLMAN};
static inline int rr_mode_count(int modes){int n=0;for(int b=modes&RR_MODE_SOLO;b;b&=b-1)n++;return n;}
#endif
