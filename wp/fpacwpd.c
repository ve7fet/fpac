/*
* fpacpwd.c
* This is the FPAC White Pages (WP) daemon
*
* It is uses to create and exchange a database of node information
* between networked nodes.
*
* It can be called with the following options:
*      -d foreground mode      don't fork to daemon mode
*      -v verbose mode         print status to syslog
*      -x debug mode           print more data to syslog
*      -b passive mode
*      -f <filename>           use alternate database filename
*
*/

#define NDEBUG
// 
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <syslog.h>
#include <errno.h>
#include <ctype.h>
#include <time.h>
#include <sys/file.h>
#include <sys/ioctl.h>
//
#include "config.h"
#include "wpdefs.h"
#include "sockevent.h"
#include "update.h"
#include "db.h"
#include "daemon.h"
#include "../pathnames.h"
#include <sys/types.h>
#include <assert.h>
#include "ax25compat.h"
#include "wp.h"

static cfg_t cfg;		/* FPAC configuration file */
static int listening_socket;
static char *wp_file = FPACWP;	/* Default file */
int verbose = FALSE;
int wp_trace_flag = 0;
static int is_daemon = 1;
static int wp_passive = 0;

/* WP contexts are indexed by socket handle */

/* Callsign of a peer WP server, printed with or without a -0 SSID */
static int is_wp_server_call(const char *call)
{
	return (strcmp(call, "WP") == 0 || strcmp(call, "WP-0") == 0);
}

struct wp_context *context[NB_MAX_HANDLES];
struct wp_adjacent *wp_adjacent_list = NULL;

/* F6BVP 2026-10-09: a vector exchange is chained to the previous one as
 * long as the vectors differ (end_transaction from the master, then a new
 * vector request from the other side). When the difference cannot be
 * resolved - e.g. the peer refuses our node records - the rounds followed
 * each other without any pause and flooded the links (several hundred
 * frames per second on 2026-10-09). Allow WPA_VECTOR_MAX_ROUNDS chained
 * rounds per WPA_VECTOR_PERIOD, then wait for the periodic exchange. */
static int vector_round_allowed(struct wp_adjacent *wpa)
{
	time_t now = time(NULL);

	if (now - wpa->round_start >= WPA_VECTOR_PERIOD) {
		wpa->round_start = now;
		wpa->round_count = 0;
	}
	if (wpa->round_count < WPA_VECTOR_MAX_ROUNDS) {
		wpa->round_count++;
		return 1;
	}
	if (wpa->round_count == WPA_VECTOR_MAX_ROUNDS) {
		wpa->round_count++;	/* Log once per window */
		syslog(LOG_WARNING, "Vectors still differ with adjacent %s%s after %d rounds, waiting for the next periodic exchange",
		       wpa->node ? wpa->node->name : "?",
		       wpa->is_unknown ? " (not in fpac.nodes)" : "", WPA_VECTOR_MAX_ROUNDS);
	}
	return 0;
}

/* F6BVP 2026-10-13: which vector version to speak with each adjacent.
 * An adjacent running FPAC 4.1 closes the session when it receives a vector
 * that is not WP_VERSION_OLD. Every adjacent is first taken for a current
 * one; if it hangs up on our request before answering it, it is spoken to
 * in the old version from then on. A vector of the current version received
 * from it proves it has been upgraded. As a session may also drop for
 * another reason just then, the current version is tried again once every
 * WPA_OLD_PROBE_PERIOD. */
static const char *adjacent_name(struct wp_adjacent *wpa)
{
	return (wpa->node ? wpa->node->name : "?");
}

/* A vector of this version was received from the adjacent: 0 = unknown version */
static int vector_version_received(struct wp_adjacent *wpa, unsigned short version)
{
	if (version != WP_VERSION && version != WP_VERSION_OLD)
		return 0;
	if (wpa && version == WP_VERSION && wpa->old_vectors) {
		wpa->old_vectors = 0;
		syslog(LOG_INFO, "Adjacent %s now speaks vector version %x", adjacent_name(wpa), WP_VERSION);
	}
	return 1;
}

/* The adjacent hung up while our vector request was waiting for its response */
static void vector_request_dropped(struct wp_adjacent *wpa)
{
	int version = wpa->vector_pending;

	wpa->vector_pending = 0;
	if (version != WP_VERSION)
		return;
	wpa->old_probe_date = time(NULL) + WPA_OLD_PROBE_PERIOD;
	if (!wpa->old_vectors) {
		wpa->old_vectors = 1;
		syslog(LOG_INFO, "Adjacent %s hung up on vector version %x: version %x from now on",
		       adjacent_name(wpa), WP_VERSION, WP_VERSION_OLD);
	}
}

/************************************************************************************
* Prototypes
************************************************************************************/

static void debug_dump(int s);
static void debug_pdu(wp_pdu *pdu);
static void rose_handler(int s);
static void do_cmd(int s, char *cmd);
static struct wp_adjacent *find_adjacent(rose_address *srose_addr);
static void vector_request(struct wp_adjacent *wpa);

/************************************************************************************
* Clients handler
************************************************************************************/

static int init_client(int client, struct full_sockaddr_rose *address)
{
	assert(context[client] == 0);	/* not checked: NDEBUG is defined */
	if (verbose) syslog(LOG_INFO, "Client handler init_client() %d", client);

	/* F6BVP 2026-09-29: a context still attached to this fd number means
	 * the previous socket was closed without close_client() (old libwp).
	 * Detach it from its adjacent and free it instead of overwriting it,
	 * otherwise the adjacent keeps pointing to a socket that is no longer
	 * its own. */
	if (context[client]) {
		syslog(LOG_WARNING, "init_client: fd %d reused, dropping stale context", client);
		if (context[client]->adjacent && context[client]->adjacent->context == client) {
			context[client]->adjacent->state = WPA_DISCONNECTED;
			context[client]->adjacent->context = -1;
			context[client]->adjacent->retry_connect_date = time(NULL) + WPA_RETRY_CONNECT;
		}
		if (context[client]->dirty_list) free(context[client]->dirty_list);
		free(context[client]);
		context[client] = NULL;
	}

	context[client] = calloc(1, sizeof(*context[client]));
	if (!context[client]) {
		close(client);
		return -1;
	}
	context[client]->address = *address;
	
	/* F6BVP 2026-10-08: ax25_ntoa() does not print a -0 SSID, so the peer
	 * WP server reads "WP", not "WP-0". Comparing with "WP-0" only typed
	 * every adjacent as WP_USER: node records were then never updated by
	 * an adjacent (db_set() without force) and broadcast_dirty() never
	 * relayed anything. Accept both spellings. */
	if (is_wp_server_call(ax25_ntoa(&address->srose_call))) {
		context[client]->type = WP_SERVER;
	}
	else {
		context[client]->type = WP_USER;
	}
	
	RegisterEventHandler(client, rose_handler);
	RegisterEventAwaited(client, READ_EVENT);	
	return 0;
}

static void close_client(int client, int active)
{
	time_t temps;

	/* P6 F6BVP 2026-06-13: close_client() must be idempotent. poll_adjacents()
	 * (P1) and the cross-connection paths can call it on an fd already closed
	 * (context[]==NULL) or on a reset adjacent (wpa->context==-1), which
	 * crashed on context[client]->dirty_list (NULL+0x48) and inside libax25
	 * (rose_ntoa on a NULL context). Guard against both. */
	if (client < 0 || !context[client]) return;

	temps = time(NULL);

	if (verbose) {
		if (!active) {
			syslog(LOG_INFO, "(%d) Disconnected by client %s @ %s", client, ax25_ntoa(&context[client]->address.srose_call), rose_ntoa(&context[client]->address.srose_addr));
		}
		else {
			syslog(LOG_INFO, "(%d) Disconnecting client %s @ %s", client, ax25_ntoa(&context[client]->address.srose_call), rose_ntoa(&context[client]->address.srose_addr));
		}
	}
	if (context[client]->dirty_list) free(context[client]->dirty_list);
	close(client);
	UnRegisterEventAwaited(client, READ_EVENT);
	UnRegisterEventAwaited(client, WRITE_EVENT);
	/* F6BVP 2026-09-30: detach the adjacent whatever the client type.
	 * The type is WP_SERVER only when the peer callsign reads "WP-0", but
	 * ax25_ntoa() never prints a -0 SSID, so every WP peer connection is
	 * typed WP_USER. The adjacent then kept pointing to this freed
	 * context: stuck "connection in progress" forever, and fpacwpd crashed
	 * in count_dirty_context() (NULL+0x48) when that context was used
	 * again (debug dump, F3KT 2026-09-30 08:36). */
	if (context[client]->adjacent && context[client]->adjacent->context == client) {
		struct wp_adjacent *wpa = context[client]->adjacent;
		if (!active && wpa->vector_pending)
			vector_request_dropped(wpa);
		wpa->vector_pending = 0;
		wpa->state = WPA_DISCONNECTED;
		wpa->context = -1;
		wpa->retry_connect_date = temps + WPA_RETRY_CONNECT;
		context[client]->adjacent = NULL;
	}	
	
	free(context[client]);
	context[client] = NULL;
}


/************************************************************************************
* ROSE socket handler
************************************************************************************/

static void rose_write_handler(int s)
{
	int dirty;
	int rc; 
	struct wp_adjacent *wpa;
	wp_pdu pdu;
	time_t temps;
	
	temps = time(NULL);

	assert(context[s]);
	wpa = context[s]->adjacent;
	
	if (wpa && (wpa->state == WPA_CONNECTING)) {
		if (verbose) syslog(LOG_INFO, "(%d) Connected to adjacent %s", s, rose_ntoa(&context[s]->address.srose_addr));
		wpa->state = WPA_CONNECTED;
		wpa->ismaster = 0;		
		wpa->vector_date = temps;	
		wpa->vector_when_nodirty = 1;
	}
	
	dirty = find_dirty_context(s);
	if (dirty < 0) {
	    if (wpa && wpa->end_no_dirty && wpa->ismaster) {
			wp_pdu pdu;
			int rc;

	        memset (&pdu, 0, sizeof(wp_pdu));
		    /* If remote is master, client notifies the end of its wp updates */
			wpa->end_no_dirty = 0;
			if (vector_round_allowed(wpa)) {
				if (verbose) syslog(LOG_INFO, "Sending end_transaction adjacent %s", rose_ntoa(&context[s]->address.srose_addr));
				pdu.type = wp_type_end_transaction;
				rc = wp_send_pdu(s, &pdu);
				if (rc) {
					close_client(s, 1);
					return;
				}
			}
		}
		/*
		if (wpa && wpa->vector_when_nodirty) {
			if (verbose) syslog(LOG_INFO, "vector_request adjacent %s", rose_ntoa(&context[s]->address.srose_addr));
			wpa->vector_when_nodirty = 0;
			vector_request(wpa);
		}
		else */
		UnRegisterEventAwaited(s, WRITE_EVENT);
	}
	else {
		if (verbose) syslog(LOG_INFO, "Sending dirty record #%d %s to adjacent %s", 		 
			            dirty,
			            ax25_ntoa(&db_records[dirty].address.srose_call),
			            rose_ntoa(&context[s]->address.srose_addr));
		memset(&pdu, 0, sizeof(wp_pdu));
		pdu.type = wp_type_set;
		pdu.data.wp = db_records[dirty];		

		/* F6BVP 2026-06-09: a deleted record older than WP_OBSOLETE makes
		 * wp_send_pdu() return -1; treating that as a link error
		 * (close_client) used to abort the whole dirty batch and block
		 * convergence. Skip such records (clear the dirty bit) instead. */
		if (pdu.data.wp.is_deleted && ancien(&pdu)) {
			clear_dirty_context(dirty, s);
			return;
		}
		/* F6BVP 2026-10-23: a valid record older than WP_MAXAGE days is
		 * not sent either; the other servers refuse it. */
		if (db_stale_live(&pdu.data.wp, time(NULL))) {
			clear_dirty_context(dirty, s);
			return;
		}
		rc = wp_send_pdu(s, &pdu);
		if (rc) {
			if (verbose) syslog(LOG_INFO, "sending dirty record to adjacent FAILED ! rc %d", rc); 		 
			close_client(s, 1);
		}
		else {
/*			if (verbose) syslog(LOG_INFO, "dirty record sent to adjacent rc %d", rc); 		 */
			clear_dirty_context(dirty, s);
		}	
	}
}

static void rose_read_handler(int s)
{
	int rc = 0;
	int again = 0;
	wp_pdu pdu;
	wp_t *wp_list;
	int i, nb;
	struct wp_info wpi;
	struct wp_adjacent *wpa;
	
	assert(context[s]);
	wpa = context[s]->adjacent;
	
	/* loop while data available */
	do {
	  memset(&pdu, 0, sizeof(wp_pdu));
	  rc = wp_receive_pdu(s, &pdu);
	  if (rc < 0) {	/* Connection lost or protocol error */
		close_client(s, 0);
		return;
	  }
	  
/*
 * reject WP record if it is deleted and callsign not in database
 * F6BVP : use a scratch buffer for the existence test so that the
 * incoming record (and its is_deleted flag) is NOT overwritten by
 * db_get() - otherwise a (R)emove from wpedit is silently reverted.
 */
	{
	wp_t chk_wp;
	if (pdu.type == wp_type_set && pdu.data.wp.is_deleted && (db_get(&pdu.data.wp.address.srose_call, &chk_wp) != 0))
		{
		if (verbose) syslog(LOG_INFO, "rose_read_handler() received deleted WP record '%s' from adjacent %s ignored (unknown callsign)",
		ax25_ntoa(&pdu.data.wp.address.srose_call),
		rose_ntoa(&context[s]->address.srose_addr));
		again = (rc == 2);   /* P3 F6BVP 2026-06-12: skip, keep session up */
		continue;
		}
	}

	  again = (rc == 2);

	  switch (pdu.type) {
	  case wp_type_set:
		/* P2 F6BVP 2026-06-12: obsolescence policy moved here from the wire
		 * codec (libwp.c). Skip an obsolete deleted record WITHOUT closing the
		 * session (the codec used to return -1 -> close_client). Mirrors the
		 * send-side skip in rose_write_handler. */
		if (pdu.data.wp.is_deleted && ancien(&pdu)) {
			if (verbose) syslog(LOG_INFO, "Ignoring obsolete deleted record %s from %s",
				ax25_ntoa(&pdu.data.wp.address.srose_call),
				rose_ntoa(&context[s]->address.srose_addr));
			break;
		}
		/* F6BVP 2026-10-23: a valid record older than WP_MAXAGE days,
		 * from another server, is ignored. A node that never purges its
		 * White Pages gave back every night the records the others had
		 * marked deleted and erased (VK7HDM, 2026-10-22). */
		if (context[s]->type != WP_USER
		    && strncmp(ax25_ntoa(&context[s]->address.srose_call), "WPEDIT", 6) != 0
		    && db_stale_live(&pdu.data.wp, time(NULL))) {
			if (verbose) syslog(LOG_INFO, "Ignoring valid record %s older than %d days from %s",
				ax25_ntoa(&pdu.data.wp.address.srose_call), WP_MAXAGE,
				rose_ntoa(&context[s]->address.srose_addr));
			break;
		}
		  /* For user client, check record validity */
		  /* if (context[s]->type != WP_USER || wp_valid(&pdu.data.wp)) {	*/

	  /* if client is WPEDIT-0 force = 1 */
		/* F6BVP 2026-10-08: tested on this client only. The former global
		 * flag, set by the first WPEDIT connection and never cleared, gave
		 * force = 1 to every client until fpacwpd was restarted. */
		/* F6BVP 2026-10-15: note which adjacent server the record comes
		 * from (local part of the record, never sent); fpacrtd draws the
		 * route to a node from it (RouteWp). A record entered here has
		 * no provenance. */
		if (strncmp(ax25_ntoa(&context[s]->address.srose_call), "WPEDIT", 6) == 0) {
			wp_set_origin(&pdu.data.wp, NULL);
			rc = db_set(&pdu.data.wp, 2);	/* sysop edit: always applied */
		}
		else {
			/* Node records only: the local part takes part in the
			 * whole-record comparisons of db_set(), so a user record
			 * set again unchanged by a client would look modified and
			 * be broadcast again. */
			wp_set_origin(&pdu.data.wp, (context[s]->type != WP_USER && pdu.data.wp.is_node)
				      ? &context[s]->address.srose_addr : NULL);
			rc = db_set(&pdu.data.wp, context[s]->type != WP_USER);
		}

		if (rc == -2) {
			  if (verbose) syslog(LOG_INFO, "Invalid received record %s from adjacent %s",
				              ax25_ntoa(&pdu.data.wp.address.srose_call),
				              rose_ntoa(&context[s]->address.srose_addr));
			rc = -1;
			close_client(s, 0);
			return;
		  }
		  /* F6BVP 2026-12-21: a user record set again unchanged (only its
		   * date differs) is left as it is and not broadcast: answer OK.
		   * Answering WP_SET_ERROR made fpad log "wp_set() error" at each
		   * connection of such a user (VK7RAK-1 every 15 min at VK7HDM). */
		  if (rc == DB_SET_UNCHANGED) {
			  pdu.data.status = WP_OK;
		  }
		  else if (rc >= 0) {
			  pdu.data.status = WP_OK;
/*			  if (verbose) syslog(LOG_INFO, "rose_read_handler() wp_type_set status WP_OK %d", pdu.data.status);*/
			  /* Broadcast this new record */
			  broadcast_dirty(rc, s);
		  }
		  else {
			  pdu.data.status = WP_SET_ERROR;
			  if (verbose) syslog(LOG_INFO, "rose_read_handler() db_set -> rc %d status WP_SET_ERROR %d", rc, pdu.data.status);
		  }
	
		  if (context[s]->type == WP_USER)  {	/* Answer only for standard clients */
			  pdu.type = wp_type_response;
			  rc = wp_send_pdu(s, &pdu);
		  }
		  else {
			  if (verbose) syslog(LOG_INFO, "Receiving record %s from adjacent %s %s",
				              ax25_ntoa(&pdu.data.wp.address.srose_call),
				              rose_ntoa(&context[s]->address.srose_addr),
							  (rc >= 0) ? "Updated" : ((rc == -1) ? "Ignored" : "Error"));	
			rc = 0;
		  }
		  break;
	  case wp_type_get:
		  rc = db_get(&pdu.data.call, &pdu.data.wp);
		  if (rc < 0) {
			  pdu.data.status = WP_GET_ERROR;
			  pdu.type = wp_type_response;
			  if (verbose) syslog(LOG_ERR, "rose_read_handler() db_set -> rc %d status WP_GET_ERROR %d", rc, pdu.data.status);
		  }
		  else {
			  pdu.type = wp_type_get_response;
		  }
		  rc = wp_send_pdu(s, &pdu);
		  wp_flush_pdu();
		  break;
	  case wp_type_info:
		  db_info(&wpi);
		  pdu.type = wp_type_info_response;
		  pdu.data.info_rsp.mask  = pdu.data.info.mask;
		  pdu.data.info_rsp.nbrec = wpi.nbrec;
		  pdu.data.info_rsp.size  = wpi.size;
		  rc = wp_send_pdu(s, &pdu);
		  wp_flush_pdu();
		  break;
	  case wp_type_get_list:
		  rc = db_list_get(&pdu.data.list_req, &wp_list, &nb);
		  if (rc < 0) {
			  pdu.data.status = WP_GET_ERROR;
			  pdu.type = wp_type_response;
			  if (verbose) syslog(LOG_ERR, "rose_read_handler() db_list_get -> rc %d status WP_GET_ERROR %d", rc, pdu.data.status);
			  rc = wp_send_pdu(s, &pdu);
			  break;
		  }
		  if (nb == 0) {
			  pdu.data.status = WP_OK;
			  pdu.type = wp_type_response;
			  rc = wp_send_pdu(s, &pdu);
		  }
		  else {
			  for (i = 0 ; i < nb ; i++) {
				  pdu.type = wp_type_get_list_response;
				  pdu.data.list_rsp.wp   = wp_list[i];
				  pdu.data.list_rsp.pos  = i;
				  pdu.data.list_rsp.next = ((i+1) != nb);
				  rc = wp_send_pdu(s, &pdu);
			  }
		  }
		  wp_flush_pdu();
		  db_list_free(&wp_list);
		  break;
	  case wp_type_ascii:
			if (verbose) syslog(LOG_INFO, "rose_read_handler() wp_type_ascii");
			do_cmd(s, pdu.data.string);
			wp_flush_pdu();
			break;		  
	  case wp_type_vector_request:
		  if (!vector_version_received(wpa, pdu.data.vector.version)) {
			  if (verbose) syslog(LOG_INFO, "Receiving vector request from %s : Bad version number %02x", rose_ntoa(&context[s]->address.srose_addr), pdu.data.vector.version);
			  rc = -1;
		  }
		  else {
			  if (verbose) syslog(LOG_INFO, "Receiving vector request from %s", rose_ntoa(&context[s]->address.srose_addr));
			  db_compute_vector(s, &pdu.data.vector);
			  if (verbose) debug_pdu(&pdu);
			  pdu.type = wp_type_vector_response;
			  if (verbose) syslog(LOG_INFO, "Sending vector response to %s", rose_ntoa(&context[s]->address.srose_addr));
			  rc = wp_send_pdu(s, &pdu);
		  }
		  break;
	  case wp_type_vector_response:
		  if (wpa)
			  wpa->vector_pending = 0;
		  if (!vector_version_received(wpa, pdu.data.vector.version)) {
			  if (verbose) syslog(LOG_INFO, "Receiving vector response from %s : Bad version number %02x", rose_ntoa(&context[s]->address.srose_addr), pdu.data.vector.version);
			  rc = -1;
		  }
		  else {
			  if (verbose) syslog(LOG_INFO, "Receiving vector response from %s", rose_ntoa(&context[s]->address.srose_addr));
			  db_compute_vector(s, &pdu.data.vector);
			  if (verbose) debug_pdu(&pdu);
		  }
		  break;
	  case wp_type_end_transaction:
		  if (wpa && wpa->vector_when_nodirty) {
			  if (verbose) syslog(LOG_INFO, "Receiving end_transaction adjacent %s", rose_ntoa(&context[s]->address.srose_addr));
			  wpa->vector_when_nodirty = 0;
			  if (vector_round_allowed(wpa))
				  vector_request(wpa);
		  }
		  break;
	  default:
		  pdu.type = wp_type_response;
		  pdu.data.status = WP_INVALID_COMMAND;
		  break;
	  }
	} while (again);
	
	if (rc) {
		close_client(s, 1);
	}
}

static void rose_handler(int s)
{
	if (GetEvent(s) & (1<<READ_EVENT)) rose_read_handler(s);
	else if (GetEvent(s) & (1<<WRITE_EVENT)) rose_write_handler(s);
}

static void listening_handler(int s)
{
	int new_client;
	struct full_sockaddr_rose address;
	unsigned int addrlen = sizeof(address);
	struct full_sockaddr_rose l_address;
/*	struct wp_adjacent *wpa;*/
	unsigned int l_addrlen = sizeof(l_address);
/*	char *fulladdr;*/
/*	node_t *node;*/
	time_t temps;
	
	temps = time(NULL);

	new_client = accept(s, (struct sockaddr *)&address, &addrlen);

	if (new_client < 0) return;
	if (verbose) syslog(LOG_INFO, "New client %s @ %s", ax25_ntoa(&address.srose_call), rose_ntoa(&address.srose_addr));
	
	if (init_client(new_client, &address)) return;

	if (!context[new_client]) {
		if (verbose) syslog(LOG_INFO, "New client context[] empty !");
		close_client(new_client, 1);
		return;
	}

	if (context[new_client]->type == WP_SERVER) {
		struct wp_adjacent *wpa;
		wpa = find_adjacent(&address.srose_addr);
		if (wpa) {
			if (verbose) syslog(LOG_INFO, "New client is adjacent %s", wpa->node->name);
			switch (wpa->state) {
			case WPA_CONNECTED:
				if (verbose) syslog(LOG_INFO, "Already connected to adjacent %s", wpa->node->name);
				close_client(new_client, 1);
				break;
			case WPA_CONNECTING:
				/* F6BVP 2026-11-13: getsockname() was the argument of an
				 * assert(), which NDEBUG (top of this file) removes: it was
				 * never called and l_address was compared uninitialized, so
				 * each side of a crossed call could keep a different
				 * session and both were lost for WPA_RETRY_CONNECT. If our
				 * address cannot be read, keep the session we opened. */
				if (getsockname(listening_socket, (struct sockaddr *)&l_address, &l_addrlen) != 0) {
					syslog(LOG_WARNING, "listening_handler: getsockname: %s", strerror(errno));
					close_client(new_client, 1);
					break;
				}
				/* Crossed connection requests : higher calling address win */
				if (memcmp(&l_address.srose_addr, &address.srose_addr, sizeof(address.srose_addr)) > 0) {
					if (verbose) syslog(LOG_INFO, "Already connecting to adjacent %s", wpa->node->name);
					close_client(new_client, 1);
					break;
				}
				else {
					close_client(wpa->context, 1);
				}
				/* Here, there is no break !!! */
			case WPA_DISCONNECTED:
				context[new_client]->adjacent = wpa;
				wpa->context = new_client;
				wpa->state = WPA_CONNECTED;
				wpa->ismaster = 1;
				wpa->vector_date = temps + WPA_VECTOR_PERIOD;
				RegisterEventAwaited(new_client, WRITE_EVENT);
				break;			
			}
		}
		else {
			node_t *node;
			
			if (verbose) syslog(LOG_INFO, "New client is unknown");
			wpa = calloc(sizeof(*wpa), 1);
			node = calloc(sizeof(*node), 1);
			
			if (!wpa || !node) {
				syslog(LOG_ERR, "listening_handler: Out of memory");
				close_client(new_client, 1);
			}
			else {
				char *fulladdr;
				
				wpa->next = wp_adjacent_list;
				wp_adjacent_list = wpa;	
				wpa->is_unknown = 1;
				wpa->node = node;
				
				fulladdr = rose_ntoa(&address.srose_addr);
				strncpy(node->dnic, fulladdr, 4);
				node->dnic[4] = 0;
				strncpy(node->addr, fulladdr+4, 6);

				node->addr[6] = 0;

				/* F6BVP 2026-10-11: name a WP server that is not one of
				 * our fpac.nodes neighbours by its ROSE address. It used
				 * to be "???", which told nothing in the log. */
				snprintf(node->name, sizeof(node->name), "%s", fulladdr);
				strcpy(node->call, "???");
				if (verbose) syslog(LOG_INFO, "listening_handler New client fulladdr %s node %s %s", fulladdr, node->dnic, node->addr);
//
				context[new_client]->adjacent = wpa;
				wpa->context = new_client;
				wpa->state = WPA_CONNECTED;
				wpa->ismaster = 1;
				wpa->vector_date = temps + WPA_VECTOR_PERIOD;
				RegisterEventAwaited(new_client, WRITE_EVENT);				
			}	
		}
	}
}

static int init_rose(void)
{	
	listening_socket = wp_listen();
	if (listening_socket < 0) return -1;
	
	RegisterEventHandler(listening_socket, listening_handler);
	RegisterEventAwaited(listening_socket, READ_EVENT);
	return 0;	
}

/************************************************************************************
* Adjacents functions 
************************************************************************************/

static int init_adjacents(cfg_t *cfg)
{
	node_t *node;
	struct wp_adjacent *wpa;
	time_t temps;
	
	temps = time(NULL);
		
	for (node=cfg->node; node; node=node->next) {
		if (node->nowp) continue;
		wpa = calloc(sizeof(*wpa), 1);
		if (!wpa) {
			syslog(LOG_ERR, "init_adjacents: Out of memory");
			return -1;
		}
		
		wpa->state = WPA_DISCONNECTED;
		wpa->node = node;
		wpa->context = -1;
		wpa->retry_connect_date = temps;
		wpa->next = wp_adjacent_list;
		wp_adjacent_list = wpa;
	}
	
	return 0;
}

static struct wp_adjacent *find_adjacent(rose_address *srose_addr)
{
	char *fulladdr;
	char dnic[5], addr[7];
	struct wp_adjacent *wpa;
	
	fulladdr = rose_ntoa(srose_addr);
	strncpy(dnic, fulladdr, 4);
	dnic[4] = 0;
	strncpy(addr, fulladdr+4, 6);
	addr[6] = 0;

	for (wpa=wp_adjacent_list; wpa; wpa=wpa->next) {
		if (!wpa->node) continue;
		if (!strcmp(addr, wpa->node->addr) && !strcmp(dnic, wpa->node->dnic)) {
			if (verbose) syslog(LOG_INFO, "wp_adjacent DNIC,address %s,%s name : %s", wpa->node->dnic, wpa->node->addr, wpa->node->name); 
			return wpa;
		}
	}
	
	return NULL;	
}

static void connect_adjacent(struct wp_adjacent *wpa)
{
	int s;
	char addr[11];
	struct full_sockaddr_rose remote;
	time_t temps;
	
	temps = time(NULL);

	if (!wpa->node) return;
	
	strcpy(addr, wpa->node->dnic);
	strcat(addr, wpa->node->addr);
		
	if (verbose) syslog(LOG_INFO, "Trying to connect adjacent %s", addr);

	wpa->retry_connect_date = temps + 120;

	remote.srose_family = AF_ROSE;
	remote.srose_ndigis = 0;
	ax25_aton_entry("WP", remote.srose_call.ax25_call);
	rose_aton(addr, remote.srose_addr.rose_addr);
	s = wp_open_remote("WP", &remote, 1);	/* Non blocking mode */
	if (s < 0) {
		if (verbose) syslog(LOG_INFO, "Unable to connect WP adjacent");
		return;
	}
	init_client(s, &remote);
	context[s]->adjacent = wpa;
	wpa->context = s;
	RegisterEventAwaited(s, WRITE_EVENT);
	wpa->state = WPA_CONNECTING;	
}

static void vector_request(struct wp_adjacent *wpa)
{
	wp_pdu pdu;
	vector_t vector;
	int s = wpa->context;
	int rc;
	time_t temps;
	
	temps = time(NULL);
			
	wpa->vector_date = temps + WPA_VECTOR_PERIOD;

	memset(&pdu, 0, sizeof(wp_pdu));
	pdu.type = wp_type_vector_request;

	/* Old version for an adjacent that refused the current one, which is
	 * tried again from time to time (see vector_version_received()) */
	vector.version = WP_VERSION;
	if (wpa->old_vectors && temps < wpa->old_probe_date)
		vector.version = WP_VERSION_OLD;
	vector.date_base = 0;
	vector.seed = random();
	db_compute_vector(-1, &vector);
	pdu.data.vector = vector;
	if (verbose) debug_pdu(&pdu);
	rc = wp_send_pdu(s, &pdu);
	if (rc < 0) {
		if (verbose) syslog(LOG_INFO, "Sending vector request FAILED !");
		close_client(s, 1);
	}
	else {
		wpa->vector_pending = vector.version;
		if (verbose) syslog(LOG_INFO, "vector request sent ! version %x rc %d", vector.version, rc);
	}
}

/* F6BVP 2026-09-15: touch our own node record's date without changing
 * anything else about it, so a stable record (address/locator/city never
 * change) doesn't silently go stale and get marked deleted by wpmaint on
 * some other node just because nothing forced a rewrite locally. Reads
 * the record back rather than keeping the startup copy around, in case
 * something else (e.g. a config reload) legitimately changed it since.
 * force=1 is required by db_set() for is_node records (see db.c). */
static void reannounce_self(time_t mytime)
{
	ax25_address call;
	wp_t wp;

	ax25_aton_entry(cfg.alt_callsign, call.ax25_call);
	if (db_get(&call, &wp) != 0) {
		syslog(LOG_WARNING, "reannounce_self: own record not found");
		return;
	}
	wp.date = mytime;
	if (db_set(&wp, 1) < 0)
		syslog(LOG_WARNING, "reannounce_self: db_set failed");
	else if (verbose)
		syslog(LOG_INFO, "reannounce_self: own record re-dated");
}

static void poll_adjacents(void)
{
	struct wp_adjacent *wpa;
	static time_t next_self_announce = 0;
	static time_t next_service_scan = 0;
	time_t mytime;

	mytime = time(NULL);

	if (next_self_announce == 0)
		next_self_announce = mytime + WP_SELF_REANNOUNCE_PERIOD;
	else if (mytime >= next_self_announce) {
		reannounce_self(mytime);
		next_self_announce = mytime + WP_SELF_REANNOUNCE_PERIOD;
	}

	if (!wp_passive && mytime >= next_service_scan) {
		announce_services(&cfg, PROC_RS_FILE, mytime);
		next_service_scan = mytime + WP_SERVICE_SCAN_PERIOD;
	}
	
	for (wpa=wp_adjacent_list; wpa; wpa=wpa->next) {
		switch (wpa->state) {
		case WPA_CONNECTED:
			if (mytime >= wpa->vector_date) {
				vector_request(wpa);
			}			
			break;
		case WPA_CONNECTING:
			/* P1 F6BVP 2026-06-12: time out a hung non-blocking ROSE connect.
			 * poll_adjacents only retries DISCONNECTED, so a connect stuck in
			 * WPA_CONNECTING (no WRITE_EVENT, no fd error - e.g. a ROSE call
			 * request that never completes nor times out) would isolate the
			 * node until a manual fpacwpd restart. retry_connect_date was
			 * already armed (+120s) by connect_adjacent; close_client() then
			 * resets the adjacent to WPA_DISCONNECTED and reschedules a retry,
			 * so the daemon self-heals. */
			if (mytime >= wpa->retry_connect_date) {
				/* F6BVP 2026-09-29: close_client() only resets the
				 * adjacent when its context still belongs to it. If the
				 * fd was closed behind our back (old libwp) and its
				 * number reused by another client, the adjacent stayed
				 * in "connection in progress" forever and WP sync with
				 * that node never resumed (seen on F3KT for 6 of its 7
				 * adjacents). Reset it here in that case. */
				if (wpa->context >= 0 && context[wpa->context] &&
				    context[wpa->context]->adjacent == wpa)
					close_client(wpa->context, 1);
				else {
					syslog(LOG_WARNING, "poll_adjacents: resetting stale connection to adjacent %s", wpa->node ? wpa->node->name : "?");
					wpa->state = WPA_DISCONNECTED;
					wpa->context = -1;
					wpa->retry_connect_date = mytime + WPA_RETRY_CONNECT;
				}
			}
			break;
		case WPA_DISCONNECTED:
			if (!wpa->is_unknown && mytime >= wpa->retry_connect_date) {
				if (!wp_passive) { /* Debug node is in passive mode */
					connect_adjacent(wpa);
				}
			}
			break; 
		}
	}

}

/************************************************************************************
* Debug dump handler 
************************************************************************************/

static void printf_pdu(int s, char *fmt, ...)
{
	wp_pdu pdu;
	va_list ap;
	
	va_start(ap, fmt);
	memset(&pdu, 0, sizeof(wp_pdu));
	vsnprintf(pdu.data.string, sizeof(pdu.data.string), fmt, ap);
	pdu.type = wp_type_ascii;
	wp_send_pdu(s, &pdu);
	
	va_end(ap);	
}

/*
static void record_dump(int index)
{
	printf(ax25_ntoa(&db_records[index].address.srose_call));
}
*/
static void debug_dump(int s)
{
	char str[256];
	char tmp[80];
	char type[40];
	int i;
	struct wp_adjacent *wpa;
	struct wp_info wpi;
	vector_t vector;
	time_t temps;
       
	temps = time(NULL);
	
	printf_pdu(s, "WP Server version %d.%d\r", WP_VERSION >> 8, WP_VERSION & 0xff);
	
	db_info(&wpi);
	printf_pdu(s, "Node %s @ %s,%s\r", cfg.callsign, cfg.dnic, cfg.address);
	printf_pdu(s, "Database (records) : size=%d used=%d\r", wpi.size, wpi.nbrec);
	
	printf_pdu(s, "\r");
	printf_pdu(s, "Client Callsign  Address     Type   Dirty\r");
	
	for (i=0; i<NB_MAX_HANDLES; i++) {
		
		if (!context[i]) continue;
		
		switch (context[i]->type) {
		case WP_USER :
			strcpy(type, "User");
			break;
		case WP_SERVER :
			strcpy(type, "Server");
			break;
		default :
			strcpy(type, "????");
			break;
		}

		printf_pdu(s, "%6d %-9s %s %-6s %d\r", 
			i, 
			ax25_ntoa(&context[i]->address.srose_call),
			fpac2asc(&context[i]->address.srose_addr),
			type,
			count_dirty_context(i));
	}

	printf_pdu(s, "\r");
	printf_pdu(s, "Adjacent-Name    Callsign  Address      State\r");

	for (wpa=wp_adjacent_list; wpa; wpa=wpa->next) {
		sprintf(str, "%-16s %-9s %s,%s ", 
			wpa->node->name, wpa->node->call, wpa->node->dnic, wpa->node->addr);
		switch (wpa->state) {
		case WPA_CONNECTED:
			printf_pdu(s, "%s connected %s #%d #dirty=%d\r", 
				str,
				(wpa->ismaster) ? "master" : "slave ",
				wpa->context,
				count_dirty_context(wpa->context));
			break;
		case WPA_CONNECTING:
			printf_pdu(s, "%s connection in progress\r", str);
			break;
		case WPA_DISCONNECTED:
			printf_pdu(s, "%s disconnected, retry in %d s\r", str,
				wpa->retry_connect_date - temps);
			break; 
		}
	}

	printf_pdu(s, "\r");
	
	printf_pdu(s, "Vector structure\r");
	vector.version = WP_VERSION;
	vector.date_base = 0;
	vector.seed = 0;
	db_compute_vector(-1, &vector);
	
	sprintf(tmp, "%s", ctime(&vector.date_base));
	tmp[strlen(tmp)-1] = '\0';
	printf_pdu(s, "Date:%s\r", tmp);
	printf_pdu(s, "Total:%d  Interv:%.2f min (%u)\r", wpi.nbrec, vector.interval/60.0, vector.interval);

	str[0] = '\0';
	for (i=0 ; i<WP_VECTOR_SIZE ; i++) {
		sprintf(tmp, "%02d:%04x/%-5d", i, vector.crc[i], vector.cnt[i]);
		strcat(str, tmp);
		if (((i+1) % 4) == 0) {
			strcat(str, "\r");
			printf_pdu(s, str);
			str[0] = '\0';
		}
		else
			strcat(str, " ");
	}

	printf_pdu(s, "=== End ===\r");
}

static void debug_pdu(wp_pdu *pdu)
{
	char str[256];
	char tmp[80];
	int i, j=0;
	
	for (i=0 ; i<WP_VECTOR_SIZE ; i++) 
		j += pdu->data.vector.cnt[i];

	syslog(LOG_INFO, "Vector structure :");
	sprintf(tmp, "%s", ctime(&pdu->data.vector.date_base));
	tmp[strlen(tmp)-1] = '\0';
	syslog(LOG_INFO, "Date %s ", tmp);
	syslog(LOG_INFO, "vector version %u seed %u Total %d Interv:%.2f min (%u)",
		       	pdu->data.vector.version, pdu->data.vector.seed, j, pdu->data.vector.interval/60.0, pdu->data.vector.interval);
/*	str[0] = '\0';
	for (i=0 ; i<WP_VECTOR_SIZE ; i++) {
		sprintf(tmp, "%02d:%05d/%-5d", i, pdu->data.vector.crc[i], pdu->data.vector.cnt[i]);
		strcat(str, tmp);
		if (((i+1) % 4) == 0) {
			strcat(str, "\r");
			syslog(LOG_INFO, "%s", str);
			str[0] = '\0';
		}
		else
			strcat(str, " ");
	}
	syslog(LOG_INFO, "%s", str);
*/
}

static void do_cmd(int s, char *cmd)
{
	debug_dump(s);
}
 
/************************************************************************************
* Main entry point 
************************************************************************************/

static void Usage(int rc)
{
	fprintf(stderr, "fpacwpd %s - FPAC White Pages daemon\n", VERSION);
	fprintf(stderr, "Usage : fpacwpd [-h] [-V] [-d] [-x] [-v] [-p] [-f wpfile]\n");
	fprintf(stderr, "-h : display this message (also -?)\n");
	fprintf(stderr, "-V : display the version\n");
	fprintf(stderr, "-d : start in foreground mode\n");
	fprintf(stderr, "-x : turn on debug mode\n");
	fprintf(stderr, "-v : turn on debug verbose mode\n");
	fprintf(stderr, "-p : turn on passive mode\n");
	fprintf(stderr, "-f wpfile : specify another wp file (default %s)\n", wp_file); 
	fprintf(stderr, "Only one fpacwpd may run at a time.\n");
	exit(rc);
}

static void process_options(int argc, char *argv[])
{
	int c;
	
	opterr = 0;	/* the messages are ours */
	do {
		c = getopt(argc, argv, "hVdvxpf:");
		switch (c) {
		case 'h':
			Usage(0);
			break;
		case '?':
			/* "-?" asks for help, anything else is an error */
			if ((optind > 1) && (strcmp(argv[optind - 1], "-?") == 0))
				Usage(0);
			fprintf(stderr, "fpacwpd: unknown option or missing value '%s'\n", argv[optind - 1]);
			Usage(1);
			break;
		case 'V':
			printf("fpacwpd %s\n", VERSION);
			exit(0);
		case 'd':
			fprintf(stderr, "Foreground mode\n");
			is_daemon = 0;
			break;
		case 'x':
			fprintf(stderr, "Debug mode\n");
			wp_debug = 1;
			break;
		case 'v':
			fprintf(stderr, "\n");
			fprintf(stderr, "Verbose mode\n");
			verbose = TRUE;
			break;		
		case 'p':
			fprintf(stderr, "Passive mode\n");
			wp_passive = 1;
			break;		
		case 'f':
			wp_file = optarg;
			fprintf(stderr, "Using file %s\n", wp_file);
			break;
		}
	} while (c != EOF);

	/* An argument that is not an option must never start a daemon */
	if (optind < argc) {
		if (strcmp(argv[optind], "?") == 0)
			Usage(0);
		fprintf(stderr, "fpacwpd: unknown argument '%s'\n", argv[optind]);
		Usage(1);
	}
}

int main(int argc, char *argv[]) 
{
	int rc;
	int fd;
	wp_t *wp;
	time_t temps;	
	
	process_options(argc, argv);

	/* Before openlog: with LOG_PERROR the message would come out twice */
	if (fpac_single_instance("fpacwpd") != 0)
		exit(1);
	
	openlog("fpacwpd", LOG_PERROR | LOG_PID, LOG_USER);	
	syslog(LOG_WARNING, "Starting version %s (built %s-%s) vector version %x Hex (%d dec) - file signature %s",
				VERSION, __DATE__, __TIME__, WP_VERSION, WP_VERSION, FILE_SIGNATURE);
	srand(time(NULL));
	
	if (cfg_open(&cfg) != 0) {
		perror("fpacwpd : error in configuration reading");
		exit(1);
	}
	
	/* No signal ! */
	signal(SIGPIPE, SIG_IGN);
	
	if (init_adjacents(&cfg)) {
		perror("fpacwpd : error init adjacents");
		exit(1);
	}
		
	rc = init_rose();
	if (rc < 0) {
		syslog(LOG_ERR, "fpacwpd : cannot init ROSE access point. Is fpad %s running ?", wp_file);
		fprintf(stderr, "fpacwpd : cannot init ROSE access point. Is fpad %s running ?\n", wp_file);
		exit(1);
	}
	
	/* Informations of the node in case of creation of database */
	/*memset(&wp, 0, sizeof(wp));*/
	wp = calloc(sizeof(*wp), 1);

	temps = time(NULL);
	wp->date = temps;
	wp->is_node = 1;
	wp->address.srose_ndigis = 0;
	strcpy(wp->city, cfg.city);
	strcpy(wp->locator, cfg.locator);
	ax25_aton_entry(cfg.alt_callsign, wp->address.srose_call.ax25_call);
	rose_aton(cfg.fulladdr, wp->address.srose_addr.rose_addr);

	rc = db_open(wp_file, wp);
	if (rc) {
		fprintf(stderr, "fpacwpd : cannot open database %s\n", wp_file);
		syslog(LOG_ERR, "fpacwpd : cannot open database %s", wp_file);
		exit(1);	
	}
		
	if (is_daemon && !daemon_start(TRUE)) {
		fprintf(stderr, "fpacwpd cannot become daemon\n");
		syslog(LOG_ERR, "fpacwpd cannot become daemon");
		exit(1);
	}
	fpac_single_instance_pid("fpacwpd");
		
	while (1) {
/*		fd = WaitEvent(1000);*/
/* wait 2 seconds = 2000 milliseconds */
		fd = WaitEvent(2000);
		if (fd >= 0) {
			ProcessEvent(fd);
		}
		else {
			poll_adjacents();
		}
		/* F6BVP 2026-11-02: wp_send_pdu() keeps the last messages in
		 * a cache that is only sent when writing to another socket.
		 * The last message of a vector exchange stayed there until
		 * any other client came (a local "S" in fpacnode sent it to
		 * F4KLO 13 s late). Send it before waiting again. */
		wp_flush_pdu();
	}
return 0;
}
