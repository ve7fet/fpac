/*
 * wp§update.c
 *
 * FPAC project
 *
 * WP inter-nodes update procedures
 *
 * F1OAT 980117
 */
#define NDEBUG

#include "wpdefs.h"
#include "sockevent.h"
#include "update.h"
#include "db.h"
#include "daemon.h"
#include <sys/types.h>
#include <assert.h>

/************************************************************************************
* Dirty bits handler
************************************************************************************/

int set_dirty_context(int record, int client)
{
	int byte_index;
	unsigned char *newlist;
	
	assert(context[client]);
	
	byte_index = record/8;
	if (byte_index >= context[client]->dirty_size) {
		newlist = realloc(context[client]->dirty_list, 1+db_header->nb_record/8);
		if (!newlist) return -1;
		memset(newlist+context[client]->dirty_size, 0, 1+db_header->nb_record/8 - context[client]->dirty_size);
		context[client]->dirty_list = newlist;
		context[client]->dirty_size = 1+db_header->nb_record/8;
	}
	
	assert(byte_index < context[client]->dirty_size);
	
	context[client]->dirty_list[byte_index] |= (1 << (record%8));
	
	RegisterEventAwaited(client, WRITE_EVENT);
	return 0;
}

int clear_dirty_context(int record, int client)
{
	int byte_index;
	
	byte_index = record/8;
	assert(byte_index < context[client]->dirty_size);
	context[client]->dirty_list[byte_index] &= ~(1 << (record%8));
	
	return 0;
}

int find_dirty_context(int client)
{
	int i;
	int record;
	unsigned char k;

	if (!context[client]->dirty_size) return -1;
	
	for (i=0; i<context[client]->dirty_size; i++) {
		if (context[client]->dirty_list[i] != 0) {
			record = 8*i;
			k = context[client]->dirty_list[i];
			while (! (k & 1) ) {
				record++;
				k = k >> 1;
			}
			return record;
		}
	}
	
	return -1;
}

int count_dirty_context(int client)
{
	int i, count = 0;;
	unsigned char k;

	/* F6BVP 2026-09-30: an adjacent may still refer to a closed client
	 * (see close_client in fpacwpd.c); never dereference a freed context. */
	if (client < 0 || !context[client]) return 0;
	if (!context[client]->dirty_size) return 0;
	
	for (i=0; i<context[client]->dirty_size; i++) {
		if (context[client]->dirty_list[i] != 0) {
			k = context[client]->dirty_list[i];
			while (k) {
				if (k & 1) count++;
				k = k >> 1;
			}
		}
	}
	
	return count;
}

void broadcast_dirty(int record, int except)
{
	int client;
	
	for (client=0; client<NB_MAX_HANDLES; client++) {
		if (client == except) continue;
		if (context[client] && context[client]->type == WP_SERVER) {
			set_dirty_context(record, client);
		}
	}
}

void set_vector_when_nodirty(int client)
{
	if (context[client]->adjacent) {
		if (context[client]->adjacent->ismaster)
			context[client]->adjacent->end_no_dirty = 1;
		else
			context[client]->adjacent->vector_when_nodirty = 1;
	}
}

/************************************************************************************
* Local services (BBS, DX cluster...)
************************************************************************************/

/* F6BVP 2026-12-17: the node announced its own callsign only. A BBS or a
 * DX cluster running beside it got a White Pages record by chance, when a
 * connection under its callsign went through fpad, and lost it after
 * WP_MAXAGE days: "c f1oyp-3" failed on every other node while F1OYP-3 was
 * listening. The kernel knows these services: they listen on the ROSE
 * address of the node. */

/* Callsigns listening on our ROSE address in "file" (/proc/net/rose), the
 * callsigns of the node and those of the daemons (WP, FPAD, ROUTE...) left
 * out. Returns their number. */
static int read_services(const cfg_t *cfg, const char *file, char list[][10], int max)
{
	char line[256], dest[16], dcall[16], src[16], scall[16];
	FILE *fp;
	int i, nb = 0;

	if ((fp = fopen(file, "r")) == NULL)
		return 0;
	while (nb < max && fgets(line, sizeof(line), fp) != NULL) {
		if (sscanf(line, "%15s %15s %15s %15s", dest, dcall, src, scall) != 4)
			continue;
		if (strcmp(dest, "*") != 0 || strcmp(src, cfg->fulladdr) != 0)
			continue;
		/* Refuses also "??????-?" and the names without a digit */
		if (strlen(scall) > 9 || wp_check_call(scall) != 0)
			continue;
		if (callsign_eq(scall, cfg->callsign) ||
		    callsign_eq(scall, cfg->alt_callsign) ||
		    callsign_eq(scall, cfg->trt_callsign))
			continue;
		for (i = 0; i < nb && !callsign_eq(list[i], scall); i++)
			;
		if (i == nb)
			strcpy(list[nb++], scall);
	}
	fclose(fp);
	return nb;
}

/* Does the record of a local service have to be written (again) ? */
static int service_is_due(const wp_t *old, const wp_t *new)
{
	long age = (long)(new->date - old->date);

	/* Removed by a sysop: leave it so for a while. Removed by wpmaint:
	 * its date is WP_MAXAGE days old, it comes back at once. */
	if (old->is_deleted)
		return age >= WP_SELF_REANNOUNCE_PERIOD;
	if (old->is_node)
		return 0;	/* belongs to that node */
	/* Written by the first version of this code with AF_ROSE in it */
	if (old->address.srose_family != 0)
		return 1;
	/* Same callsign seen elsewhere: not at once, two nodes with the same
	 * service would take the record from each other at every scan */
	if (old->address.srose_ndigis != 0 ||
	    memcmp(&old->address.srose_addr, &new->address.srose_addr, sizeof(rose_address)) != 0)
		return age >= WP_SERVICE_MOVE_DELAY;
	return age >= WP_SELF_REANNOUNCE_PERIOD;
}

/* Give a user record to each local service, and date it again before it gets
 * too old. A service must be there at two scans in a row: a socket that is
 * about to call out looks like a listening one for a moment. */
void announce_services(const cfg_t *cfg, const char *file, time_t now)
{
	static char seen[WP_MAX_SERVICES][10];
	static int nb_seen = 0;
	char list[WP_MAX_SERVICES][10];
	wp_t wp, old;
	int i, j, nb, rc;

	nb = read_services(cfg, file, list, WP_MAX_SERVICES);
	for (i = 0; i < nb; i++) {
		for (j = 0; j < nb_seen && !callsign_eq(seen[j], list[i]); j++)
			;
		if (j == nb_seen)
			continue;

		memset(&wp, 0, sizeof(wp));
		wp.date = now;
		/* srose_family stays 0, as in every record that came over the
		 * wire: the whole address enters the vector CRC, and AF_ROSE
		 * here made the vectors of the neighbours differ for good */
		if (ax25_aton_entry(list[i], wp.address.srose_call.ax25_call) != 0 ||
		    rose_aton(cfg->fulladdr, wp.address.srose_addr.rose_addr) != 0)
			continue;
		if (db_get(&wp.address.srose_call, &old) == 0) {
			if (!service_is_due(&old, &wp))
				continue;
			if (!old.is_node) {
				memcpy(wp.name, old.name, sizeof(wp.name));
				memcpy(wp.city, old.city, sizeof(wp.city));
				memcpy(wp.locator, old.locator, sizeof(wp.locator));
			}
		}
		rc = db_set(&wp, 1);
		if (rc >= 0) {
			syslog(LOG_INFO, "Local service %s @ %s announced", list[i], cfg->fulladdr);
			broadcast_dirty(rc, -1);
		}
		else
			syslog(LOG_WARNING, "Local service %s: db_set failed (%d)", list[i], rc);
	}
	memcpy(seen, list, nb * sizeof(list[0]));
	nb_seen = nb;
}
