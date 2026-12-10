#include <elf.h>
#include <fcntl.h>//open
#include <sys/mman.h>
#include <unistd.h>//ssize_t
#include <stdint.h>
#include "woody.h"
#include "parser.h"
#include "libft.h"

static bool	is_valid_elf_eident(unsigned char e_ident[])
{
	if (e_ident[EI_MAG0] != ELFMAG0 || e_ident[EI_MAG1] != ELFMAG1 || e_ident[EI_MAG2] != ELFMAG2 || e_ident[EI_MAG3] != ELFMAG3)
		return (false);
	if (e_ident[EI_CLASS] != ELFCLASS64)// only 64bits
		return (false);
	if (e_ident[EI_DATA] != ELFDATA2LSB)// only little endien
		return (false);
	if (e_ident[EI_VERSION] != EV_CURRENT)
		return (false);
	return (true);
}

static bool assert_elf_header(Elf64_Ehdr const * const header)
{
	bool const	is_eident_valid = is_valid_elf_eident((unsigned char*)header->e_ident);
	if (!is_eident_valid)
		return (false);
	if (header->e_type != ET_EXEC && header->e_type != ET_DYN)// only executable
		return (false);
	if (header->e_version != EV_CURRENT)
		return (false);
	if (header->e_machine != EM_X86_64)
		return (false);
	if (header->e_phentsize != sizeof(Elf64_Phdr))
		return (false);
	if (header->e_phnum == 0 || header->e_phnum >= UINT16_MAX - 1)
		return (false);
	return (true);
}

static bool	is_valid_elf_header(t_content const * const content)
{
	size_t const		len = content->len;
	char const * const	file = content->head;
	Elf64_Ehdr			elf_header;

	if (len < sizeof(elf_header))
		return (false);
	ft_memmove(&elf_header, file, sizeof(Elf64_Ehdr));

	if (!assert_elf_header(&elf_header))
		return (false);
	return (true);
}

static Elf64_Off	get_aligned_stub_poffset(size_t	original_len)
{
	uint64_t	page_size = 0x1000;
	size_t		new_len = (original_len + page_size - 1) & ~(page_size - 1);
	return (new_len);
}

static Elf64_Addr	get_stub_vaddr(Elf64_Phdr *last_load_header)
{
	if (!last_load_header) return (0);
	Elf64_Addr	max_vaddr_end = last_load_header->p_vaddr + last_load_header->p_memsz;
	Elf64_Addr	vaddr = 0;
	uint64_t	page_size = 0x1000;

	vaddr = (max_vaddr_end + page_size - 1) / page_size * page_size;
	return (vaddr);
}

static bool is_range_overlap(Elf64_Off enc_s, Elf64_Off enc_e, Elf64_Off tgt_s, Elf64_Off tgt_e)
{
	if (enc_s < tgt_e && tgt_s < enc_e)
		return (true);
	
	return (false);
}

static bool	has_forbidden_overlap(t_content const *c)
{
	Elf64_Off const		enc_off_start = c->executable_header->p_offset;
	Elf64_Off const		enc_off_end = enc_off_start + c->executable_header->p_filesz;
	Elf64_Off const		enc_vaddr_start = c->executable_header->p_vaddr;
	Elf64_Off const		enc_vaddr_end = enc_vaddr_start + c->executable_header->p_filesz;	

	if (enc_off_start < sizeof(Elf64_Ehdr))
	return (true); // elfheader is in enc
	
	Elf64_Off const		phdr_start = c->elf_header->e_phoff;
	Elf64_Off const		phdr_end = phdr_start + (size_t)c->elf_header->e_phnum * sizeof(Elf64_Phdr);
	if (is_range_overlap(enc_off_start, enc_off_end, phdr_start, phdr_end))
		return (true); // program header in enc

	for (size_t i = 0; i < c->elf_header->e_phnum; i++)
	{
		Elf64_Phdr	*ph;
		Elf64_Off	crnt_offset = c->elf_header->e_phoff + (i * sizeof(Elf64_Phdr));

		ph = (Elf64_Phdr*)(c->head + crnt_offset);
		Elf64_Word ptype = ph->p_type;
		if (ptype != PT_INTERP && ptype != PT_DYNAMIC && ptype != PT_GNU_RELRO && ptype != PT_TLS)
			continue ;
		

		if (ph->p_filesz > 0)
		{
			if (ph->p_offset > c->len || ph->p_filesz > c->len - ph->p_offset) // overflow
				return (true);
			if (is_range_overlap(enc_off_start, enc_off_end, ph->p_offset, ph->p_offset + ph->p_filesz)) // check actual file
				return (true);
		}

		if (ph->p_memsz > 0)
		{
			if (ph->p_memsz > UINT64_MAX - ph->p_vaddr) // overflow
				return (true);
			if (is_range_overlap(enc_vaddr_start, enc_vaddr_end, ph->p_vaddr, ph->p_vaddr + ph->p_memsz)) // check memory space
				return (true);
		}
	}
	return (false);
}

static int	fill_content(t_content *content)
{
	content->elf_header = (Elf64_Ehdr*)content->head;
	content->original_entry_point = content->elf_header->e_entry;

	Elf64_Ehdr const	*ehdr = content->elf_header;
	Elf64_Off const		phdr_offset = ehdr->e_phoff;
	uint16_t const		phnum = ehdr->e_phnum;
	uint16_t const		phentsize = ehdr->e_phentsize;
	Elf64_Addr			max_addr = 0;
	size_t const		phdr_table_size = (size_t)phnum * sizeof(Elf64_Phdr);

	if (phdr_offset % _Alignof(Elf64_Phdr) != 0 || phdr_offset > content->len || phdr_table_size > content->len - phdr_offset)
		return (-1);
	
	for (size_t i = 0; i < phnum; i++)
	{
		Elf64_Phdr	*crnt;
		Elf64_Off	crnt_offset = phdr_offset + (i * phentsize);

		crnt = (Elf64_Phdr*)(content->head + crnt_offset);
		if (crnt->p_type == PT_LOAD)
		{
			if (crnt->p_offset > content->len || crnt->p_filesz > content->len - crnt->p_offset)
				return (-1);
			if (crnt->p_filesz > crnt->p_memsz)
				return (-1);
			if (crnt->p_memsz > UINT64_MAX - crnt->p_vaddr)
				return (-1);
			Elf64_Addr	seg_start = crnt->p_vaddr;
			Elf64_Addr	seg_end = seg_start + crnt->p_memsz;
			if (seg_end > UINT64_MAX - 0xFFF)
				return (-1);
			if (crnt->p_flags & PF_X)
			{
				Elf64_Addr	oep = content->original_entry_point;
				if (seg_start <= oep && oep < seg_end) // encrypt PT_LOAD && PF_X && has OEP
				{
					content->executable_header = crnt;
					content->executable_header->p_flags |= PF_W;// in place decryption has to be writable
				}
			}
			if (seg_end > max_addr)
			{
				max_addr = seg_end;
				content->last_load_header = crnt;
			}
		}
	}
	if (!content->executable_header || !content->last_load_header || content->executable_header->p_filesz == 0)
		return (-1);
	else if (has_forbidden_overlap(content))
		return (-1);
	else
		return (0);
}

char const *mutate_original_content(t_ctx *ctx, char const * const file_name)
{
	off_t		len = 0;

	ctx->in_fd = open(file_name, O_RDONLY | O_NONBLOCK);
	if (ctx->in_fd < 0)
		return ("Open Error");
	
	len = lseek(ctx->in_fd, 0, SEEK_END);
	if (len <= 0)
		return ("lseek error");
	ctx->data.len = (size_t)len;
	ctx->data.head = mmap(NULL, (size_t)ctx->data.len, PROT_WRITE | PROT_READ, MAP_PRIVATE, ctx->in_fd, 0);
	if (ctx->data.head == MAP_FAILED)
		return ("mmap failed");
	if (!is_valid_elf_header(&ctx->data))
		return ("invalid elf header");
	int res = fill_content(&ctx->data);
	if (res < 0)
		return ("invalid elf pheader");

	ctx->data.stub_vaddr = get_stub_vaddr(ctx->data.last_load_header);
	ctx->data.stub_poffset = get_aligned_stub_poffset(ctx->data.len);
	return (NULL);
}
