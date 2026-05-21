/**
 * @file pcd_soap.h
 * @brief Anteturi gSOAP folosite direct de clienti/server (IWYU)
 */
#ifndef PCD_SOAP_H
#define PCD_SOAP_H

#include "soapH.h"      /* IWYU pragma: export */
#include "soapStub.h"   /* IWYU pragma: export */

typedef struct {
    struct soap *handle;
    const char  *endpoint;
} soap_conn_t;

#endif /* PCD_SOAP_H */
