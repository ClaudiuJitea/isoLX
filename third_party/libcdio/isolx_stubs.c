/*
 * isoLX: stubs for the libcdio CD-ROM driver layer, which isoLX does not use.
 * Same approach as Rufus's iso.c: images are always opened as plain streams.
 */
#include <cdio/cdio.h>

CdIo_t* cdio_open(const char* psz_source, driver_id_t driver_id)
{
	(void)psz_source; (void)driver_id;
	return NULL;
}

void cdio_destroy(CdIo_t* p_cdio)
{
	(void)p_cdio;
}
