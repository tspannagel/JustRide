// recorder.c on a normal folder: a card that can't be read or written for a moment must never
// cost a ride. A folder in place of a file gives the errors (fopen for reading works, every read
// fails with EISDIR; fopen for writing fails).
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "recorder.h"
#include "sdfile.h"
#include "test.h"

#define START 1790000000u
#define USER "sd/u1/"

static const rec_info_t INFO = {.user_id = "u1", .workout = "Test", .ftp_w = 200, .weight_kg = 80, .max_hr = 185};
static char s_id[32];

static bool exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

static int lines(const char *p)
{
    FILE *f = fopen(p, "r");
    int n = 0, c;
    while (f && (c = fgetc(f)) != EOF) {
        n += c == '\n';
    }
    if (f) {
        fclose(f);
    }
    return n;
}

static void put(const char *p, const char *text)
{
    FILE *f = fopen(p, "w");
    CHECK(f != NULL);
    fputs(text, f);
    fclose(f);
}

static char *file(const char *ext)
{
    static char p[2][64];
    static int i;
    i = !i;
    snprintf(p[i], sizeof(p[i]), USER "%s.%s", s_id, ext);
    return p[i];
}

static void fresh_card(void)
{
    CHECK(system("rm -rf sd && mkdir -p sd/u1") == 0);
}

// Starts a ride and records n seconds; the id comes from the journal
static void ride(int n)
{
    CHECK(recorder_start(START, &INFO));
    FILE *j = fopen("sd/.journal", "r");
    CHECK(j && fscanf(j, "%31s", s_id) == 1);
    if (j) {
        fclose(j);
    }
    for (int i = 0; i < n; i++) {
        ride_sample_t s = {.t_s = (uint32_t)i, .ts_utc = START + (uint32_t)i, .power_w = 150};
        recorder_add(&s);
    }
}

static void test_recover(void)
{
    fresh_card();
    ride(600);  // power cut here: the CSV has every 10 s block, the journal is there
    recorder_recover();
    CHECK(!exists("sd/.journal"));
    CHECK(exists(file("fit")));
    CHECK_EQ(lines(USER "summary.csv"), 2);
    CHECK_EQ(lines(file("csv")), 601);
}

static void test_recover_unreadable_keeps_the_ride(void)
{
    fresh_card();
    ride(600);
    char csv[64];
    strcpy(csv, file("csv"));
    CHECK(rename(csv, "sd/real.csv") == 0 && mkdir(csv, 0775) == 0);
    recorder_recover();
    CHECK(exists("sd/.journal"));
    CHECK(exists(csv));
    CHECK(!exists(USER "summary.csv"));
    // The card reads again: the next try saves everything
    CHECK(rmdir(csv) == 0 && rename("sd/real.csv", csv) == 0);
    recorder_recover_retry();
    CHECK(!exists("sd/.journal"));
    CHECK_EQ(lines(csv), 601);
    CHECK_EQ(lines(USER "summary.csv"), 2);
}

static void test_recover_unreadable_journal(void)
{
    fresh_card();
    ride(600);
    CHECK(rename("sd/.journal", "sd/j") == 0 && mkdir("sd/.journal", 0775) == 0);
    recorder_recover();
    CHECK(exists(file("csv")));
    CHECK(rmdir("sd/.journal") == 0 && rename("sd/j", "sd/.journal") == 0);
    recorder_recover_retry();
    CHECK(!exists("sd/.journal"));
    CHECK_EQ(lines(USER "summary.csv"), 2);
}

static void test_short_ride_discarded(void)
{
    fresh_card();
    ride(30);
    recorder_recover();
    CHECK(!exists("sd/.journal"));
    CHECK(!exists(file("csv")));
}

// The CSV can't be opened at the start, the card is back at the end
static void test_csv_from_memory(void)
{
    int16_t bests[METRICS_N_BESTS];
    fresh_card();
    ride(1);
    recorder_finish(bests);  // too short: only to learn the id
    fresh_card();
    CHECK(rmdir("sd/u1") == 0);
    put("sd/u1", "");  // a file where the rider's folder should be
    CHECK(recorder_start(START, &INFO));
    for (int i = 0; i < 300; i++) {
        ride_sample_t s = {.t_s = (uint32_t)i, .ts_utc = START + (uint32_t)i, .power_w = 150};
        recorder_add(&s);
    }
    CHECK(remove("sd/u1") == 0 && mkdir("sd/u1", 0775) == 0);
    CHECK(recorder_finish(bests));
    CHECK_EQ(lines(file("csv")), 301);
    CHECK_EQ(bests[0], 150);
}

static void test_restore_tables(void)
{
    fresh_card();
    put(USER "summary.csv.tmp", "a\nb\n");  // power cut between remove and rename
    put(USER "bests.csv", "a\n");
    put(USER "bests.csv.tmp", "half");  // power cut while writing the copy
    recorder_recover();
    CHECK_EQ(lines(USER "summary.csv"), 2);
    CHECK(!exists(USER "summary.csv.tmp"));
    CHECK_EQ(lines(USER "bests.csv"), 1);
    CHECK(!exists(USER "bests.csv.tmp"));
}

static void test_replace(void)
{
    fresh_card();
    put("sd/a.tmp", "new\n");
    CHECK(sdfile_replace("sd/a.tmp", "sd/a"));  // nothing to replace
    CHECK_EQ(lines("sd/a"), 1);
    put("sd/a.tmp", "new\nnew\n");
    CHECK(sdfile_replace("sd/a.tmp", "sd/a"));
    CHECK_EQ(lines("sd/a"), 2);
    CHECK(!exists("sd/a.tmp"));
    // The old file can't be removed (open elsewhere on the device, a full folder here)
    CHECK(mkdir("sd/b", 0775) == 0);
    put("sd/b/x", "");
    put("sd/b.tmp", "new\n");
    CHECK(!sdfile_replace("sd/b.tmp", "sd/b"));
    CHECK(exists("sd/b/x"));
    CHECK(!exists("sd/b.tmp"));
}

int main(void)
{
    char dir[] = "/tmp/jr_rec_XXXXXX";
    CHECK(mkdtemp(dir) && chdir(dir) == 0);
    recorder_init();
    test_recover();
    test_recover_unreadable_keeps_the_ride();
    test_recover_unreadable_journal();
    test_short_ride_discarded();
    test_csv_from_memory();
    test_restore_tables();
    test_replace();
    CHECK(system("rm -rf sd") == 0 && chdir("/") == 0 && rmdir(dir) == 0);
    return test_summary("recorder");
}
