* 6800 mode. INX must be the single byte 08.
* PSCT plus an absolute reset vector is what xld places.

	NAM	m6800step
	PSCT
start
	NOP
	LDAA	#$2A
	STAA	>$1234
	INX
	LDAA	<$30
	LDAA	0,X
	RTS

	ASCT
	ORG	$FFFE
	FDB	start
	END	start
