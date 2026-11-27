#ifndef _UTILITY_H_
# define _UTILITY_H_
# include <stddef.h>
# include <sys/types.h>

# define NO_FD (-1)

ssize_t	write_to_fd(int dst_fd, char *src, size_t len);
void	perror_exit(int exit_code, char *msg, int fd);

#endif
