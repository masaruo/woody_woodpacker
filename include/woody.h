#ifndef _WOODY_H_
# define _WOODY_H_
# include <stddef.h>
# include <elf.h>


typedef struct s_content
{
	char		*head;
	size_t		len;
	Elf64_Ehdr	*elf_header;
	Elf64_Phdr	*executable_header;
	Elf64_Off	executable_header_offset;
	Elf64_Phdr	*last_load_header;
	Elf64_Off	last_load_header_offset;
	Elf64_Addr	original_entry_point;
	Elf64_Addr	stub_vaddr;
	Elf64_Off	stub_poffset;
}	t_content;

typedef struct s_payload
{
	uint64_t	executable_segment_addr;
	uint64_t	executable_segment_size;
	uint64_t	original_entry_point;
	uint64_t	stub_vaddr;
	char		key[16];
}	t_payload;

typedef struct s_file
{
	char	*head;
	size_t	len;
}	t_file;

typedef struct s_ctx
{
	int			in_fd;
	t_content	data;
	t_file		woody;
	int			out_fd;
}	t_ctx;

#endif
