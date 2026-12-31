#include <string>

#include <gtest/gtest.h>

#include "opengate/text.h"
#include "opengate/topics.h"

namespace {

using namespace opengate;

TEST(Text, Utf8Validity) {
  EXPECT_TRUE(is_valid_utf8(""));
  EXPECT_TRUE(is_valid_utf8("plain"));
  EXPECT_TRUE(is_valid_utf8("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x9a\xaa"));
  EXPECT_FALSE(is_valid_utf8("\x80"));              // lone continuation
  EXPECT_FALSE(is_valid_utf8("\xc3"));              // truncated
  EXPECT_FALSE(is_valid_utf8("\xc0\x80"));          // overlong
  EXPECT_FALSE(is_valid_utf8("\xed\xa0\x80"));      // surrogate
  EXPECT_FALSE(is_valid_utf8("\xf4\x90\x80\x80"));  // above U+10FFFF
  EXPECT_FALSE(is_valid_utf8("\xff"));
}

TEST(Text, Printable) {
  EXPECT_TRUE(is_printable_utf8("Gate caf\xc3\xa9"));
  EXPECT_FALSE(is_printable_utf8("a\tb"));
  EXPECT_FALSE(is_printable_utf8(std::string("a\0b", 3)));
  EXPECT_FALSE(is_printable_utf8("a\x7f"));
  EXPECT_FALSE(is_printable_utf8("a\xc2\x85"));  // C1 control
  EXPECT_TRUE(is_printable_ascii("~ !"));
  EXPECT_FALSE(is_printable_ascii("caf\xc3\xa9"));
  EXPECT_FALSE(is_printable_ascii("a\nb"));
}

TEST(Text, Ipv4AndHostNames) {
  for (const char* good : {"127.0.0.1", "192.168.50.10", "0.0.0.0", "255.255.255.255"}) {
    EXPECT_TRUE(is_ipv4_address(good)) << good;
  }
  for (const char* bad : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "01.2.3.4", "1.2.3.", ".1.2.3",
                          "1..2.3", "a.b.c.d", "1.2.3.4 ", "localhost", "1.2.3.-4"}) {
    EXPECT_FALSE(is_ipv4_address(bad)) << bad;
  }
  for (const char* good : {"pool.ntp.org", "a", "time-1.example.com", "0.pool.ntp.org"}) {
    EXPECT_TRUE(is_hostname(good)) << good;
  }
  for (const char* bad : {"", "-a.example", "a-.example", "a..b", "a_b.example", "a b",
                          ".example", "example."}) {
    EXPECT_FALSE(is_hostname(bad)) << bad;
  }
  EXPECT_FALSE(is_hostname(std::string(64, 'a')));
  EXPECT_TRUE(is_hostname(std::string(63, 'a')));
  for (const char* good : {"opengate-pi5.local", "192.168.50.10", "0.pool.ntp.org", "a"}) {
    EXPECT_TRUE(is_host(good)) << good;
  }
  // Only digits and dots: meant as an address, so it must be one.
  for (const char* bad : {"", ".", "1.2.3", "256.1.1.1", "192.168.50.010", "a b", "::1"}) {
    EXPECT_FALSE(is_host(bad)) << bad;
  }
  EXPECT_TRUE(equal_ignoring_case("OpenGate-Pi5.LOCAL", "opengate-pi5.local"));
  EXPECT_TRUE(equal_ignoring_case("", ""));
  EXPECT_FALSE(equal_ignoring_case("a", "ab"));
  EXPECT_FALSE(equal_ignoring_case("@", "`")) << "only letters have two cases";
}

TEST(Topics, Identifiers) {
  EXPECT_TRUE(is_valid_identifier("main"));
  EXPECT_TRUE(is_valid_identifier("Keypad_2-north"));
  EXPECT_TRUE(is_valid_identifier(std::string(64, 'a')));
  EXPECT_FALSE(is_valid_identifier(std::string(65, 'a')));
  for (const char* bad : {"", "a/b", "a+b", "a#", "a b", "caf\xc3\xa9", "a.b"}) {
    EXPECT_FALSE(is_valid_identifier(bad)) << bad;
  }
  for (const char* reserved : {"keypad", "actuator", "auth", "audit", "log", "gate", "system",
                               "qr", "alpr", "status"}) {
    EXPECT_TRUE(is_reserved_node_id(reserved)) << reserved;
  }
  EXPECT_FALSE(is_reserved_node_id("Keypad"));  // case-sensitive
  EXPECT_FALSE(is_reserved_node_id("keypad-main"));
}

TEST(Topics, Names) {
  EXPECT_EQ(area_topic_root("main"), "hoa/gate/main");
  EXPECT_EQ(status_topic("main", "keypad-main"), "hoa/gate/main/keypad-main/status");
  EXPECT_EQ(diagnostic_topic("main", "keypad-main"), "hoa/gate/main/log/keypad-main");
}

TEST(Topics, PublishTopicAndFilterSyntax) {
  EXPECT_TRUE(is_valid_publish_topic("hoa/gate/main/log/x"));
  EXPECT_TRUE(is_valid_publish_topic("/"));
  for (const char* bad : {"", "a/+/b", "a/#", "a\xff"}) {
    EXPECT_FALSE(is_valid_publish_topic(bad)) << bad;
  }
  EXPECT_FALSE(is_valid_publish_topic(std::string("a\0b", 3)));

  for (const char* good : {"a/b", "a/+/b", "+", "#", "a/#", "+/+/#", "a//b"}) {
    EXPECT_TRUE(is_valid_topic_filter(good)) << good;
  }
  for (const char* bad : {"", "a/#/b", "a/b#", "a+/b", "a/+b", "#/a", "a/##"}) {
    EXPECT_FALSE(is_valid_topic_filter(bad)) << bad;
  }
}

TEST(Topics, Matching) {
  EXPECT_TRUE(topic_matches_filter("a/b/c", "a/b/c"));
  EXPECT_FALSE(topic_matches_filter("a/b/c", "a/b"));
  EXPECT_FALSE(topic_matches_filter("a/b", "a/b/c"));
  EXPECT_TRUE(topic_matches_filter("a/+/c", "a/b/c"));
  EXPECT_FALSE(topic_matches_filter("a/+/c", "a/b/x/c"));
  EXPECT_TRUE(topic_matches_filter("a/+", "a/"));
  EXPECT_FALSE(topic_matches_filter("a/+", "a"));
  EXPECT_TRUE(topic_matches_filter("a/#", "a/b/c"));
  EXPECT_TRUE(topic_matches_filter("a/#", "a"));  // the parent level too
  EXPECT_FALSE(topic_matches_filter("a/#", "ab"));
  EXPECT_TRUE(topic_matches_filter("#", "a/b"));
  EXPECT_FALSE(topic_matches_filter("#", "$SYS/broker"));
  EXPECT_FALSE(topic_matches_filter("+/broker", "$SYS/broker"));
  EXPECT_TRUE(topic_matches_filter("hoa/gate/main/log/+", "hoa/gate/main/log/keypad-main"));
  EXPECT_FALSE(topic_matches_filter("hoa/gate/main/log/+", "hoa/gate/other/log/keypad-main"));
  // Wildcards in the topic are not a topic name.
  EXPECT_FALSE(topic_matches_filter("a/+", "a/+"));
}

TEST(Topics, FilterOverlap) {
  EXPECT_TRUE(topic_filters_overlap("a/b", "a/b"));
  EXPECT_FALSE(topic_filters_overlap("a/b", "a/c"));
  EXPECT_TRUE(topic_filters_overlap("a/+", "a/b"));
  EXPECT_TRUE(topic_filters_overlap("a/+", "+/b"));
  EXPECT_FALSE(topic_filters_overlap("a/+", "a/b/c"));
  EXPECT_TRUE(topic_filters_overlap("a/#", "a/b/c"));
  EXPECT_TRUE(topic_filters_overlap("a/#", "a"));
  EXPECT_TRUE(topic_filters_overlap("#", "x/y"));
  EXPECT_TRUE(topic_filters_overlap("a/+/c/#", "a/b/+"));
  EXPECT_FALSE(topic_filters_overlap("a/+/c", "a/b/d"));
  EXPECT_FALSE(topic_filters_overlap("a/b/#", "a/c/#"));
}

}  // namespace
