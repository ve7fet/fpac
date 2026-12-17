/******************************************************
 * fpaccmd.c                                          *
 * FPAC project.            FPAC PAD                  *
 *                                                    *
 * Parts of code from different sources of ax25-utils *
 *                                                    *
 * F6FBB 05-1997                                      *
 *                                                    *
 ******************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <syslog.h>
#include <ctype.h>

#include <time.h>
/*#include <sys/types.h>*/
/*#include <sys/fcntl.h>*/
#include <sys/file.h>
/*#include <sys/stat.h>*/
#include <sys/ioctl.h>
/*#include <sys/socket.h>*/

#include "ax25compat.h"
#include "node.h"
#include "io.h"


#define CMDBUF_LEN	1024	/* command line made from an alias */
#define ALIAS_DEPTH	8	/* aliases calling each other */

/*
 * Add src to dest, which holds size bytes and already has len of them.
 * Returns the new length, -1 when src does not fit.
 */
static int add_text (char *dest, int size, int len, const char *src)
{
	int n = strlen (src);

	if (len < 0 || len + n >= size)
		return -1;
	memcpy (dest + len, src, n + 1);
	return len + n;
}

/*
 * Replace the %... of an alias. F6BVP 2026-12-17: the words typed by the
 * user were copied whatever their length, and a word holding ".." left
 * tmpbuf as it was, not initialised. Returns -1 when the result does not
 * fit in dest: a command cut short would be another command.
 */
static int expand_string (char *dest, int size, char *src, int argc, char **argv)
{
	char tmpbuf[CMDBUF_LEN], def[64];
	char *p1, *cp;
	int n, skip, t, len = 0;

	dest[0] = '\0';
	p1 = src;
	while (*p1)
	{
		if (*p1 == '%')
		{
			p1++;
			skip = 1;
			t = 0;
			def[0] = 0;
			tmpbuf[0] = '\0';
			if (*p1 == '{')
			{
				p1++;
				if ((cp = strchr (p1, '}')) != NULL)
				{
					skip = cp - p1 + 1;
					cp = p1;
					if (*cp != '}' && *++cp == ':')
					{
						cp++;
						n = min (skip - 3, 63);
						strncpy (def, cp, n);
						def[n] = 0;
					}
				}
			}
			switch (*p1)
			{
			case 'u':
			case 'U':
				t = add_text (tmpbuf, sizeof (tmpbuf), 0, User.call);
				if ((cp = strrchr (tmpbuf, '-')))
					*cp = 0;
				break;
			case 's':
			case 'S':
				t = add_text (tmpbuf, sizeof (tmpbuf), 0, User.call);
				break;
			case 'p':
			case 'P':
				t = add_text (tmpbuf, sizeof (tmpbuf), 0, User.ul_name);
				if ((cp = strrchr (tmpbuf, '-')))
					*cp = 0;
				break;
			case 'r':
			case 'R':
				t = add_text (tmpbuf, sizeof (tmpbuf), 0, User.ul_name);
				break;
			case 't':
			case 'T':
				switch (User.ul_type)
				{
				case AF_AX25:
					strcpy (tmpbuf, "ax25");
					break;
				case AF_NETROM:
					strcpy (tmpbuf, "netrom");
					break;
				case AF_ROSE:
					strcpy (tmpbuf, "rose");
					break;
				case AF_INET:
					strcpy (tmpbuf, "inet");
					break;
				case AF_UNSPEC:
					strcpy (tmpbuf, "host");
					break;
				}
				break;
			case '0':
			case '1':
			case '2':
			case '3':
			case '4':
			case '5':
			case '6':
			case '7':
			case '8':
			case '9':
				n = *p1 - '0';
				if (n < argc)
				{
					/* ".." is not allowed */
					if (strstr (argv[n], "..") == NULL)
						t = add_text (tmpbuf, sizeof (tmpbuf), 0, argv[n]);
				}
				else
					t = add_text (tmpbuf, sizeof (tmpbuf), 0, def);
				break;
			case '*':
				for (n = 1; n < argc; n++)
				{
					t = add_text (tmpbuf, sizeof (tmpbuf), t, " ");

					/* ".." is not allowed */
					if (strstr (argv[n], "..") == NULL)
						t = add_text (tmpbuf, sizeof (tmpbuf), t, argv[n]);
				}
				break;
			case '\0':		/* "%" at the end of the alias */
				skip = 0;
				/* fall through */
			default:
				strcpy (tmpbuf, "%");
				break;
			}
			if (t == -1)
				return -1;
			if (isalpha ((unsigned char) *p1))
			{
				if (isupper ((unsigned char) *p1))
					strupr (tmpbuf);
				else
					strlwr (tmpbuf);
			}
			if ((len = add_text (dest, size, len, tmpbuf)) == -1)
				return -1;
			p1 += skip;
		}
		else
		{
			if (len + 1 >= size)
				return -1;
			dest[len++] = *p1++;
			dest[len] = '\0';
		}
	}
	return len;
}

/* This function is straight from *NOS */

static char *parse_string (char *str)
{
	char *cp = str;
	unsigned long num;

	while (*str != '\0' && *str != '\"')
	{
		if (*str == '\\')
		{
			str++;
			switch (*str++)
			{
			case 'n':
				*cp++ = '\n';
				break;
			case 't':
				*cp++ = '\t';
				break;
			case 'v':
				*cp++ = '\v';
				break;
			case 'b':
				*cp++ = '\b';
				break;
			case 'r':
				*cp++ = '\r';
				break;
			case 'f':
				*cp++ = '\f';
				break;
			case 'a':
				*cp++ = '\007';
				break;
			case '\\':
				*cp++ = '\\';
				break;
			case '\"':
				*cp++ = '\"';
				break;
			case 'x':
				--str;
				num = strtoul (str, &str, 16);
				*cp++ = (char) num;
				break;
			case '0':
			case '1':
			case '2':
			case '3':
			case '4':
			case '5':
			case '6':
			case '7':
				--str;
				num = strtoul (str, &str, 8);
				*cp++ = (char) num;
				break;
			case '\0':
				return NULL;
			default:
				*cp++ = *(str - 1);
				break;
			};
		}
		else
		{
			*cp++ = *str++;
		}
	}
	if (*str == '\"')
		str++;					/* skip final quote */
	*cp = '\0';					/* terminate string */
	return str;
}

/* size: number of pointers in argv, the NULL at the end included */
int parse_args_n (char **argv, int size, char *cmd)
{
	int ct = 0;
	int quoted;

	while (ct < size - 1)
	{
		quoted = 0;
		while (*cmd && isspace (*cmd))
			cmd++;
		if (*cmd == 0)
			break;
		if (*cmd == '"')
		{
			quoted++;
			cmd++;
		}
		argv[ct++] = cmd;
		if (quoted)
		{
			if ((cmd = parse_string (cmd)) == NULL)
				return 0;
		}
		else
		{
			while (*cmd && !isspace (*cmd))
				cmd++;
		}
		if (*cmd)
			*cmd++ = 0;
	}
	argv[ct] = NULL;
	return ct;
}

int parse_args (char **argv, char *cmd)
{
	return parse_args_n (argv, 32, cmd);
}

int cmdparse (struct cmd *list, char *cmdline)
{
	struct cmd *cmdp;
	int argc;
	int ret;
	char *argv[32];
	/* One buffer per level: the words of an alias called by another one
	 * are in the buffer of the first. */
	char cmdbuf[CMDBUF_LEN];
	static int depth = 0;

	if ((argc = parse_args (argv, cmdline)) == 0 || *argv[0] == '#')
		return 0;
	for (cmdp = list; cmdp != NULL; cmdp = cmdp->next)
	{
		if (cmdp->valid == FALSE || 
			strlen (argv[0]) < cmdp->len ||
			strlen (argv[0]) > strlen (cmdp->name))
			continue;
		if (strncasecmp (cmdp->name, argv[0], strlen (argv[0])) == 0)
			break;
	}
	if (cmdp == NULL)
		return -1;
	strlwr (argv[0]);

	switch (cmdp->type)
	{
	case CMD_INTERNAL:
		return (*cmdp->function) (argc, argv);
	case CMD_ALIAS:
		/* F6BVP 2026-12-17: an alias that comes back to itself used
		 * to go on until the stack was full. */
		if (depth >= ALIAS_DEPTH)
		{
			node_msg (T("%s: this alias calls itself, see fpac.conf"), cmdp->name);
			return 0;
		}
		if (expand_string (cmdbuf, sizeof (cmdbuf), cmdp->command, argc, argv) == -1)
		{
			node_msg (T("%s: command line too long"), cmdp->name);
			return 0;
		}
		++depth;
		ret = cmdparse (list, cmdbuf);
		--depth;
		if (ret == -1)
		{
			/* cmdparse() cut the line into words: build it again */
			expand_string (cmdbuf, sizeof (cmdbuf), cmdp->command, argc, argv);
			argc = parse_args (argv, cmdbuf);
			return extcmd (cmdp, argv);
		}
		return ret;
	}
	return -1;
}

void insert_cmd (struct cmd **list, struct cmd *new)
{
	struct cmd *tmp, *p;

	/* Check if command already exists */
	for (p = *list; p != NULL; p = p->next)
	{
		if ((strcasecmp (new->name, p->name) == 0) && (new->len == p->len))
		{
			free (new->name);
			if (new->command)
				free (new->command);
			if (new->path)
				free (new->path);
			free (new);
			return;
		}
	}

	if (*list == NULL || strcasecmp (new->name, (*list)->name) < 0)
	{
		tmp = *list;
		*list = new;
		new->next = tmp;
	}
	else
	{
		for (p = *list; p->next != NULL; p = p->next)
			if (strcasecmp (new->name, p->next->name) < 0)
				break;
		tmp = p->next;
		p->next = new;
		new->next = tmp;
	}
}

int add_internal_cmd (struct cmd **list, char *name, int len, int visible, int (*function) (int argc, char **argv))
{
	struct cmd *new;

	if ((new = calloc (1, sizeof (struct cmd))) == NULL)
	{
		node_perror ("add_internal_cmd: calloc", errno);
		return -1;
	}
	new->name = strdup (name);
	new->len = len;
	new->type = CMD_INTERNAL;
	new->function = function;
	new->visible = visible;
	new->valid = 1;
	insert_cmd (list, new);
	return 0;
}

void free_cmdlist (struct cmd *list)
{
	struct cmd *tmp;

	while (list != NULL)
	{
		free (list->name);
		if (list->command)
			free (list->command);
		if (list->path)
			free (list->path);
		tmp = list;
		list = list->next;
		free (tmp);
	}
}

int add_alias_cmd (struct cmd **list, char *cmd, char *arg)
{
	struct cmd *new;
	int len = 0;

	if ((new = calloc (1, sizeof (struct cmd))) == NULL)
	{
		node_perror ("do_alias: malloc", errno);
		return -2;
	}
	new->name = strdup (cmd);
	while (isupper (new->name[len]))
		len++;
	/* Ok. So they can't read... */
	if (len == 0)
	{
		strupr (new->name);
		len = strlen (new->name);
	}
	new->len = len;

	new->command = strdup (arg);
	new->type = CMD_ALIAS;
	new->valid = (strlen(arg) > 0);
	
	insert_cmd (list, new);
	return 0;
}
