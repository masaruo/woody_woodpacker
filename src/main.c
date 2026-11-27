#include <fcntl.h>//open
#include <sys/mman.h>//munmap
#include <unistd.h>//close
#include <stdlib.h>//free
#include "utility.h"
#include "rc4.h"
#include "woody.h"
#include "parser.h"
#include "inject.h"

int packer(char const * const file_name)
{
	t_content	data;
	t_file		woody;
	char		key[KEYSIZE];

	data = mutate_original_content(file_name);
	generate_key(key, KEYSIZE);
	encrypt(&data, key);

	woody = create_packed_file(&data, key);
	int res = munmap(data.head, data.len);
	int new_fd = open("woody", O_WRONLY | O_TRUNC | O_CREAT, 0777);
	if (res == -1 || new_fd == -1)
	{
		free(woody.head);
		perror_exit(1, "interval error.", new_fd);
	}
	write_to_fd(new_fd, woody.head, woody.len);
	free(woody.head);
	close(new_fd);
	return (0);
}

int main(int argc, char **argv)
{
	if (argc != 2)
		perror_exit(1, "invalid number of arguments.", NO_FD);
	int res = packer(argv[1]);
	return (res);
}
