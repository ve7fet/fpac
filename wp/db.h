extern wp_header *db_header;	/* Database file header */
extern wp_t *db_records;	/* Database file records */

int db_list_get(list_req_t *req, wp_t **wp, int *nb);
void db_list_free(wp_t **wp);
int db_get(ax25_address *call, wp_t *wp);
/* db_set() result when a user client sets a record again with only its
 * date changed: nothing to store and nothing to broadcast, not an error. */
#define DB_SET_UNCHANGED	(-3)
int db_set(wp_t *wp, int force);
void db_compute_vector(int dirty, vector_t *vector);
int db_stale_live(const wp_t *wp, time_t now);
int db_open(char *file, wp_t *wp);
void db_close(void);
void db_info(struct wp_info *wpi);
