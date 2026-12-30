// A relay on this PC, for tests: port 3479 of the given address, user "u", password "p".
#include "juice/juice.h"
#include <stdio.h>
#include <windows.h>

int main(int argc, char **argv) {
	const char *ip = argc > 1 ? argv[1] : "127.0.0.1";
	juice_server_credentials_t cred = {"u", "p", 20};
	juice_server_config_t c = {0};
	c.credentials = &cred;
	c.credentials_count = 1;
	c.max_allocations = 20;
	c.max_peers = 32;
	c.bind_address = ip;
	c.external_address = ip;
	c.port = 3479;
	c.relay_port_range_begin = 40100;
	c.relay_port_range_end = 40200;
	c.realm = "test";
	juice_set_log_level(JUICE_LOG_LEVEL_WARN);
	if (!juice_server_create(&c)) return 1;
	puts("relay up");
	fflush(stdout);
	Sleep(120000);
	return 0;
}
