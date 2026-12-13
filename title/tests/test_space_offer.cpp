// What the service says about the room, and the words the title makes of it: the header's free-space text (with and without
// downloads still to arrive, and the drive's name), the Downloads screen's line, and the offer of another drive.
#include "check.hpp"
#include "shell_model.hpp"
#include "space_offer.hpp"

using namespace dm;

namespace {

json::Value parse(const std::string &text) {
	json::ParseResult r = json::parse(text);
	CHECK(r.ok);
	return r.value;
}

Snapshot connected_with(const std::string &space) {
	Snapshot s;
	s.daemon.state = DaemonState::Connected;
	s.space.value = parse(space);
	s.space.at_ms = 5;
	return s;
}

} // namespace

TEST(the_header_says_free_when_nothing_is_still_to_arrive) {
	// "179 GB free" as it always was: older services do not say what is pending either
	CHECK_EQ(strip_text(connected_with("{\"ok\":true,\"free\":192188399616}")).space, std::string("179 GB free"));
	CHECK_EQ(strip_text(connected_with("{\"ok\":true,\"free\":192188399616,\"free_now\":192457234432,\"pending\":0,\"root\":\"/data\"}")).space,
	         std::string("179 GB free"));
	CHECK(strip_text(connected_with("{\"ok\":true,\"need\":0}")).space.empty());                    // not known
	CHECK(strip_text(connected_with("{\"ok\":true,\"free\":-1,\"pending\":0}")).space.empty());     // the service could not tell
}

TEST(the_header_says_after_downloads_while_some_are_still_to_arrive) {
	const StripText t = strip_text(connected_with("{\"ok\":true,\"free\":192188399616,\"free_now\":442381631488,\"pending\":250000000000,\"root\":\"/data\"}"));
	CHECK_EQ(t.space, std::string("179 GB free after downloads"));
	CHECK_EQ(t.space_compact, std::string("179 GB free after queue"));   // for a strip with no room for the longer words
}

TEST(the_header_names_a_drive_that_is_not_the_internal_storage) {
	CHECK_EQ(strip_text(connected_with("{\"ok\":true,\"free\":192188399616,\"pending\":0,\"root\":\"/mnt/usb0\"}")).space, std::string("USB 0: 179 GB free"));
	const StripText t = strip_text(connected_with("{\"ok\":true,\"free\":192188399616,\"pending\":1,\"root\":\"/mnt/ext1\"}"));
	CHECK_EQ(t.space, std::string("Extended drive 1: 179 GB free after downloads"));
	CHECK_EQ(t.space_compact, std::string("Extended drive 1: 179 GB free after queue"));
	// the internal storage is the default and is not named
	CHECK_EQ(strip_text(connected_with("{\"ok\":true,\"free\":192188399616,\"pending\":1,\"root\":\"/data\"}")).space, std::string("179 GB free after downloads"));
}

TEST(the_downloads_line_says_both_numbers_while_something_is_still_to_arrive) {
	const json::Value busy = parse("{\"ok\":true,\"free\":192188399616,\"free_now\":442381631488,\"pending\":250000000000,\"root\":\"/data\"}");
	CHECK_EQ(downloads_space_line(busy), std::string("Internal storage: 412 GB free now, 179 GB after the queue"));
	const json::Value usb = parse("{\"ok\":true,\"free\":192188399616,\"free_now\":442381631488,\"pending\":1,\"root\":\"/mnt/usb0\"}");
	CHECK_EQ(downloads_space_line(usb), std::string("USB 0: 412 GB free now, 179 GB after the queue"));
	// nothing to arrive: one number, the same the header shows
	const json::Value idle = parse("{\"ok\":true,\"free\":192188399616,\"free_now\":192457234432,\"pending\":0,\"root\":\"/data\"}");
	CHECK_EQ(downloads_space_line(idle), std::string("Internal storage: 179 GB free"));
	// a service that does not say which drive: "Storage"; that knows nothing: no line
	CHECK_EQ(downloads_space_line(parse("{\"ok\":true,\"free\":192188399616}")), std::string("Storage: 179 GB free"));
	CHECK(downloads_space_line(parse("{\"ok\":true,\"need\":0}")).empty());
}

TEST(an_answer_is_read_with_its_drives) {
	const SpaceAnswer a = parse_space(parse("{\"ok\":true,\"free\":10,\"free_now\":20,\"pending\":10,\"need\":30,\"fits\":false,\"why\":\"fat32\",\"fat32\":true,"
	                                         "\"root\":\"/mnt/usb0\",\"drives\":[{\"root\":\"/data\",\"folder\":\"/data/dl\",\"free\":50,\"need\":30,\"fits\":true},"
	                                         "{\"root\":\"/mnt/usb1\"}]}"));
	CHECK(a.known && !a.fits && a.fat32);
	CHECK_EQ(a.why, std::string("fat32"));
	CHECK_EQ(a.root, std::string("/mnt/usb0"));
	CHECK_EQ(a.free_now, int64_t(20));
	CHECK_EQ(a.drives.size(), size_t(1));   // a drive without a folder is of no use
	CHECK_EQ(a.drives[0].folder, std::string("/data/dl"));
	CHECK(a.drives[0].fits);
	CHECK(!parse_space(parse("{\"ok\":true}")).known);   // nothing about room
	CHECK(!parse_space(json::Value()).known);
}

TEST(the_offer_when_the_answer_could_not_be_had_has_the_services_words_and_no_drives) {
	const SpaceOffer o = make_offer(SpaceAnswer(), "/mnt/usb0/dl", "In /mnt/usb0/dl: not enough space on this drive: needs 8.0 GB, 1.0 GB free.");
	CHECK_EQ(o.heading, std::string("Not enough space"));
	CHECK(o.body.find("needs 8.0 GB, 1.0 GB free") != std::string::npos);
	CHECK(o.choices.empty() && o.none.empty());   // nothing is claimed about drives it knows nothing of
	const SpaceOffer plain = make_offer(SpaceAnswer(), "/mnt/usb0/dl");
	CHECK_EQ(plain.body, std::string("There is not enough room on USB 0."));
}

TEST(the_offer_lists_only_what_fits_roomiest_first_and_counts_equal_drives_in_the_services_order) {
	SpaceAnswer a = parse_space(parse("{\"ok\":true,\"free\":1,\"need\":10,\"fits\":false,\"why\":\"space\",\"root\":\"/data\",\"drives\":["
	                                  "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/a\",\"free\":100,\"need\":10,\"fits\":true},"
	                                  "{\"root\":\"/mnt/usb1\",\"folder\":\"/mnt/usb1/a\",\"free\":5,\"need\":10,\"fits\":false},"
	                                  "{\"root\":\"/mnt/ext0\",\"folder\":\"/mnt/ext0/a\",\"free\":100,\"need\":10,\"fits\":true},"
	                                  "{\"root\":\"/mnt/ext1\",\"folder\":\"/mnt/ext1/a\",\"free\":900,\"need\":10,\"fits\":true}]}"));
	const SpaceOffer o = make_offer(a, "/data/a");
	CHECK_EQ(o.choices.size(), size_t(3));
	CHECK_EQ(o.choices[0].label, std::string("Extended drive 1"));   // the roomiest: preselected
	CHECK_EQ(o.choices[1].label, std::string("USB 0"));              // equal room: the service's order
	CHECK_EQ(o.choices[2].label, std::string("Extended drive 0"));
	CHECK(!o.drives_title.empty() && o.none.empty());
}

TEST(a_drive_the_service_could_not_measure_is_not_offered) {
	const SpaceAnswer a = parse_space(parse("{\"ok\":true,\"free\":1,\"need\":10,\"fits\":false,\"why\":\"space\",\"root\":\"/data\",\"drives\":["
	                                        "{\"root\":\"/mnt/usb0\",\"folder\":\"/mnt/usb0/a\",\"free\":-1,\"need\":10,\"fits\":true}]}"));
	CHECK(make_offer(a, "/data/a").choices.empty());
}

TEST(the_offer_for_a_fat32_drive_says_so_and_what_no_other_drive_can_do) {
	const SpaceAnswer a = parse_space(parse("{\"ok\":true,\"free\":999,\"need\":5,\"fits\":false,\"why\":\"fat32\",\"fat32\":true,\"root\":\"/mnt/usb0\",\"drives\":["
	                                        "{\"root\":\"/mnt/usb1\",\"folder\":\"/mnt/usb1/a\",\"free\":900,\"need\":5,\"fits\":false,\"fat32\":true}]}"));
	const SpaceOffer o = make_offer(a, "/mnt/usb0/a");
	CHECK_EQ(o.heading, std::string("Too big for this drive"));
	CHECK(o.choices.empty());
	CHECK_EQ(o.none, std::string("No other drive can hold a file of 4 GB or more."));
}

TEST_MAIN()
