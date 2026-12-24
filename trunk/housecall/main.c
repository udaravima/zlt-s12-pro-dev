/* housecall: the phone menu of the house. */
#include <stdio.h>
#include <string.h>
#include "admin.h"
#include "serve.h"

int main(int argc, char **argv)
{
	if (argc == 1)
		return serve_main();
	if (!strcmp(argv[1], "door"))
		return door_main(argc, argv);
	if (!strcmp(argv[1], "admin"))
		return admin_main(argc, argv);
	fprintf(stderr, "usage: housecall | housecall door <channel type> <number> | housecall admin <command>\n");
	return 1;
}
