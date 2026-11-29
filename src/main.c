#include <fcntl.h>//open
#include <sys/mman.h>//munmap
#include <unistd.h>//close
#include <stdlib.h>//free
#include "libft.h"
#include "utility.h"
#include "rc4.h"
#include "woody.h"
#include "parser.h"
#include "inject.h"

static void	init_ctx(t_ctx *ctx)
{
	ft_bzero(ctx, sizeof(*ctx));
	ctx->data.head = MAP_FAILED;
	ctx->in_fd = NO_FD;
	ctx->out_fd = NO_FD;
	ctx->woody.head = NULL;
}

static void	destroy_ctx(t_ctx *ctx)
{
	if (ctx->in_fd >= 0)
	{
		close(ctx->in_fd);
		ctx->in_fd = NO_FD;
	}
	if (ctx->out_fd >= 0)
	{
		close(ctx->out_fd);
		ctx->out_fd = NO_FD;
	}
	if (ctx->data.head != MAP_FAILED && ctx->data.head != NULL)
	{
		munmap(ctx->data.head, ctx->data.len);
		ctx->data.head = MAP_FAILED;
	}
	free(ctx->woody.head);
	ctx->woody.head = NULL;
}

static char const	*packer(t_ctx *ctx, char const * const file_name)
{
	char const	*err;
	char		key[KEYSIZE];
	char const	*infested;
	
	err = mutate_original_content(ctx, file_name);
	if (err != NULL)
		return (err);
	err = generate_key(key, KEYSIZE);
	if (err != NULL)
		return (err);
	err = encrypt(&ctx->data, key);
	if (err != NULL)
		return (err);
	infested = create_packed_file(ctx, key);	
	if (infested != NULL)
		return (infested);
	ctx->out_fd = open("woody", O_WRONLY | O_TRUNC | O_CREAT, 0777);
	if (ctx->out_fd < 0)
		return ("failed to open fd to write infested file");
	ssize_t wrote_len = write_to_fd(ctx->out_fd, ctx->woody.head, ctx->woody.len);
	if (wrote_len < 0)
		return ("failed to write infested file");
	return (NULL);
}

int main(int argc, char **argv)
{	
	if (argc != 2)
		perror_exit(1, "invalid number of arguments.");
	
	t_ctx		ctx;
	init_ctx(&ctx);
	char const	*err = packer(&ctx, argv[1]);
	destroy_ctx(&ctx);
	if (err == NULL)
		return (0);
	else
		perror_exit(1, err);
}
