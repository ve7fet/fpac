# Protocoles des applications FPAC

Brouillon 2, 30 décembre 2026.
Bernard Pidoux, F6BVP.
Traduction française du texte anglais « FPAC application protocols » ;
en cas de doute, le texte anglais fait foi.

## Statut et objet

FPAC est un logiciel de nœud pour Linux, écrit à l'origine par
Jean-Paul Roubelat, F6FBB.
Il fonctionne au-dessus de la couche paquet ROSE du noyau Linux, et
d'AX.25.

Ce document décrit les trois protocoles que les nœuds FPAC utilisent
entre eux :

1. l'**annonce FPAC/1**, une trame UI par laquelle un nœud se fait
   connaître sur ses ports AX.25 (section 3) ;
2. l'**échange des routes**, transporté dans des appels ROSE vers
   l'indicatif FPACRT (section 4) ;
3. les **pages blanches**, transportées dans des appels ROSE vers
   l'indicatif WP (section 5).

**Ces protocoles ne font pas partie de ROSE.**
Ce sont des protocoles d'application : FPAC ouvre des appels ROSE comme
n'importe quelle autre application, et ce qui circule dans ces appels
est défini par FPAC seul.
ROSE lui-même est décrit dans un document séparé, « Couche paquet de
ROSE : une spécification descriptive »
(<https://f6bvp.org/rose-spec-fr.html>).

Le texte décrit FPAC 4.2.3 et dit ce qui a changé depuis la 4.2 ;
il a été vérifié sur une capture de 24 heures faite sur le nœud FPAC
F6BVP-8 les 2 et 3 décembre 2026.
La conception de l'échange des routes, avec les raisons de chaque règle,
est dans `doc/dynamic-routes.md` (en anglais) ; ce document donne ce qui
passe sur l'air.

## 1. Indicatifs d'un nœud FPAC

Un nœud FPAC a plusieurs indicatifs, réglés dans `/etc/ax25/fpac.conf`,
en général avec des SSID qui se suivent :

| Mot-clé | Exemple | Usage |
|---|---|---|
| `L2call` | F6BVP-12 | accès AX.25 des utilisateurs au nœud |
| `L3call` | F6BVP-13 | ROSE : les liens AX.25 entre commutateurs |
| `Trcall` | F6BVP-15 | traçage des routes |

Le nœud a aussi une adresse ROSE de 10 chiffres : son DNIC et son
adresse à 6 chiffres, par exemple 2080 835201.

## 2. Services : quel indicatif est appelé

ROSE n'a pas de numéros de port : sur le nœud qui répond pour l'adresse
appelée, c'est l'**indicatif appelé** qui choisit l'application.
FPAC utilise ces indicatifs pour ses services :

| Indicatif appelé | Service | Programme |
|---|---|---|
| `WP` (SSID 0) | serveur des pages blanches | `fpacwpd` |
| `FPACRT` (SSID 0) | échange des routes | `fpacrtd` |
| `ROUTE` (SSID 0) | traçage des routes | `fpacroute` |
| tout autre | une station d'utilisateur : FPAC s'y connecte en AX.25 | `fpad` |

Un appel vers un indicatif sur lequel aucun programme FPAC n'écoute est
pris par `fpad` comme l'appel d'une station d'utilisateur : `fpad`
inscrit l'appelant dans les pages blanches et tente une connexion AX.25
vers une station de cet indicatif.
C'est pourquoi un nœud n'appelle jamais FPACRT chez un voisin dont il ne
sait pas qu'il fait tourner `fpacrtd` (section 4.1).

## 3. Annonce FPAC/1

### 3.1 Trame

Une annonce FPAC/1 est une trame UI d'AX.25 :

- source : le `L3call` du nœud ;
- destination : `QST-0` pour une annonce à tous, ou le `L3call` d'un
  nœud pour une réponse directe ;
- PID 0xF0 (pas de couche 3) ;
- champ d'information : une ligne de texte ASCII terminée par un retour
  chariot (0x0D).

Exemple tiré de la capture :

    F6BVP-13 > QST-0, UI, PID 0xF0
    FPAC/1 L2=F6BVP-12 L3=F6BVP-13 NUA=2080835201 V=4.2-rc6 RT=1<CR>

### 3.2 Ligne

La ligne commence par `FPAC/1` et une espace : le nom du protocole et sa
version.
`FPAC/1` se lit « annonce FPAC, format version 1 », à la manière de
`HTTP/1.1` : un format que les anciens récepteurs ne sauraient pas lire
correctement s'appellerait `FPAC/2`, et ils l'ignoreraient.
De nouveaux champs n'exigent pas de nouvelle version (voir plus bas les
règles du récepteur).
Viennent ensuite des champs `CLÉ=valeur`, séparés par des espaces :

| Champ | Valeur |
|---|---|
| `L2` | le `L2call` du nœud |
| `L3` | le `L3call` du nœud ; doit être la source de la trame |
| `NUA` | l'adresse ROSE du nœud : 10 chiffres décimaux |
| `V` | la version de FPAC, pour information |
| `RT` | 1 si le nœud fait tourner `fpacrtd` et annonce ou apprend des routes, sinon 0 |

Un récepteur :

- ignore une ligne qui ne commence pas par `FPAC/1 ` ;
- lit les champs dans n'importe quel ordre et ignore les champs qu'il ne
  connaît pas, pour qu'on puisse en ajouter plus tard sans changer de
  version ;
- ignore l'annonce si `NUA` n'a pas 10 chiffres, si `L3` manque, ou si
  `L3` n'est pas l'indicatif source de la trame ;
- ignore ses propres annonces.

### 3.3 Quand elle est émise

Un nœud réglé avec `FpacAnnounce = yes` dans `fpac.conf` émet son
annonce vers `QST-0` sur les ports AX.25 de ses voisins : au démarrage,
puis toutes les 30 minutes, à 2 minutes près.

Quand il entend l'annonce d'un nœud qu'il appelle déjà, ou d'un nouveau
nœud qu'il accepte, il répond par sa propre annonce envoyée à ce seul
nœud (destination : son `L3call`), au plus une fois toutes les 10
minutes pour chaque nœud.

### 3.4 Ce qu'un nœud en fait

Ce qui suit est le comportement de FPAC 4.2.2 et suivantes, donné pour que les trames
vues sur l'air aient un sens ; il n'est pas nécessaire pour les décoder.

- Un voisin connu dont la session d'échange des routes est coupée est
  appelé aussitôt.
- Un nœud encore inconnu, avec `RT=1`, est traité selon `FpacDiscover`
  dans `fpac.conf` :
  - `yes` (par défaut) : il est accepté à titre provisoire : le nœud
    pose une route ROSE vers son adresse et l'appelle sur FPACRT ;
  - `ask` : il est noté et attend l'opérateur sysop
    (`fpacrtd -a INDICATIF` l'accepte, `fpacrtd -x INDICATIF` le
    refuse) ;
  - `no` : il est seulement noté dans le journal.
- Un nœud n'est pas accepté quand son adresse a déjà une route écrite
  par l'opérateur, appartient à un autre voisin, ou quand trop de nœuds
  sont déjà acceptés à titre provisoire (8).
- Un nœud accepté à titre provisoire qui termine trois sessions de suite
  avant d'avoir répondu n'est plus appelé pendant une heure.
  Il est essayé de nouveau quand il est entendu après ce délai, puis
  après deux heures, quatre, et ainsi de suite jusqu'à 24 heures, tant
  qu'il refuse.
  L'opérateur peut l'accepter tout de suite (`fpacrtd -a INDICATIF`) ou
  le refuser pour de bon (`fpacrtd -x INDICATIF`).
  Avant la 4.2.2, il n'était plus appelé jusqu'à ce que l'opérateur
  l'accepte.

## 4. Échange des routes (FPACRT)

### 4.1 Session

L'échange des routes se fait dans un appel ROSE entre deux nœuds
voisins :

- adresse appelée : l'adresse du voisin ;
- indicatif appelé : `FPACRT` ;
- indicatif appelant : `FPACRT` ;
- l'un ou l'autre nœud peut appeler ; un nœud n'appelle un voisin que
  si son bloc Node dans `fpac.nodes` porte `Route = yes`, ou si le
  voisin a été accepté grâce à son annonce FPAC/1.

Le premier appel part 30 secondes après le démarrage de `fpacrtd`.
Un appel qui échoue est retenté après 1 minute, puis 5 minutes, puis
toutes les 30 minutes, ou toutes les 5 minutes tant qu'un autre voisin
annonce ce nœud, qui est donc en vie.

Depuis FPAC 4.2.2, une session ne compte que si le lien AX.25 direct vers
le voisin est ouvert.
Quand ce lien est coupé, l'appel ROSE peut encore joindre le voisin par
un autre nœud : les nœuds n'utilisent alors aucune route de cette session
et n'y envoient aucune ligne `R` ou `W`.
La session est fermée après une minute, puis toutes les 5 minutes, pour
appeler le voisin par le lien direct.

### 4.2 Messages

Les données de l'appel sont du texte ASCII simple, un message par ligne.
Un émetteur termine chaque ligne par un retour chariot (0x0D).
Un récepteur accepte un retour chariot ou un saut de ligne comme fin de
ligne, et traite les données de l'appel comme un flux : un paquet Data
de ROSE peut contenir plusieurs lignes, et une ligne peut être coupée
entre deux paquets.

| Message | Sens |
|---|---|
| `FPACRT <v> <indicatif>` | ouverture : version du protocole (1) et `L3call` de l'émetteur |
| `R <adresse> <masque> <coût>` | route : destination, masque, coût |
| `W <adresse> <masque>` | retrait de cette route |
| `E <n>` | fin d'une table complète de n routes |

- `<adresse>` compte 10 chiffres décimaux.
- `<masque>` est le nombre de chiffres significatifs : 10 pour un nœud,
  4 pour tout un DNIC.
  Les autres masques ne sont ni émis ni acceptés.
- `<coût>` est le nombre de sauts depuis l'origine de la route : 0
  quand l'émetteur est lui-même l'origine.

Exemples tirés de la capture :

    FPACRT 1 F6BVP-9
    R 2080835201 10 1
    W 5050626300 10
    E 11

### 4.3 Déroulement

1. À l'établissement de l'appel, chaque côté envoie sa ligne `FPACRT`.
2. Un côté qui reçoit une ligne `FPACRT` d'une autre version, ou toute
   autre première ligne, libère l'appel.
3. Après la ligne `FPACRT` de l'autre côté, chaque côté envoie sa table
   complète : une ligne `R` par route, puis `E` avec le nombre de
   routes.
4. Chaque côté renvoie sa table complète toutes les 30 minutes.
5. Entre deux tables, un changement (une route apprise, perdue, ou dont
   le coût a changé) est envoyé en lignes `R` ou `W` isolées environ 10
   secondes plus tard ; des changements rapprochés partent ensemble.

### 4.4 Règles

Les règles complètes, et leurs raisons, sont dans
`doc/dynamic-routes.md`.
En résumé :

- Un récepteur ajoute 1 au coût qu'il reçoit ; une route dont le coût
  dépasse alors 6 est ignorée, et aucune route de coût supérieur à 6
  n'est émise.
- Un nœud n'annonce jamais une destination au voisin par lequel il joint
  cette destination (horizon partagé).
- Un nœud annonce sa propre adresse au coût 0, et tout un DNIC au coût 0
  seulement quand son opérateur l'a déclaré sortie de ce DNIC
  (`RouteOrigin`), et seulement tant que le lien vers ce DNIC est
  ouvert.
- Avec `RouteNeighbours = yes`, un nœud annonce aussi, au coût 1,
  l'adresse d'un voisin direct dont le lien est ouvert, même si ce
  voisin ne fait pas tourner `fpacrtd`.
- Depuis FPAC 4.2.1, un voisin qui fait tourner `fpacrtd` et qui est
  joint par la route que `fpacrtd` a posée pour lui est annoncé de la
  même façon aux autres voisins, sans ce mot-clé.
- Une route reste valable jusqu'à ce que le voisin la retire (`W`),
  jusqu'à ce que trois tables complètes de suite l'omettent, ou jusqu'à
  la fin de la session.
- Un nœud qui tient des routes d'un voisin et n'a reçu de lui aucune
  table complète depuis 90 minutes libère l'appel.

## 5. Pages blanches (WP)

### 5.1 Ce qu'elles contiennent

Les pages blanches sont une base de données des stations, partagée par
tous les nœuds FPAC.
Chaque fiche donne, pour un indicatif, l'adresse ROSE du nœud où cette
station a été vue en dernier, éventuellement les digipeaters pour la
joindre, un nom, une ville et un locator.
Les nœuds ont aussi des fiches, marquées comme telles.

Depuis FPAC 4.2.3, `fpacwpd` donne aussi une fiche d'utilisateur à chaque
service local, comme une BBS ou un cluster DX, à l'écoute sur l'adresse
ROSE du nœud, et la redate tous les 7 jours.

Un nœud apprend une fiche quand une station l'utilise, quand
l'opérateur modifie ses pages blanches, ou par un voisin ; il transmet
ce qu'il apprend à ses autres voisins, pour que chaque fiche arrive à
chaque nœud.

### 5.2 Session

Les pages blanches sont échangées dans un appel ROSE entre deux nœuds
voisins :

- adresse appelée : l'adresse du voisin ;
- indicatif appelé : `WP` (SSID 0) ;
- indicatif appelant : `WP`.

`fpacwpd` appelle chaque voisin des blocs Node de son `fpac.conf`, sauf
ceux marqués `NoWp`, et accepte les appels de ses voisins.
L'appel reste ouvert ; un appel qui échoue est retenté après 2 minutes.

Les programmes du nœud lui-même (l'interface utilisateur, l'éditeur
`wpedit`, l'outil de liste `wplist`) utilisent les mêmes messages pour
interroger et mettre à jour le serveur des pages blanches.

### 5.3 Messages (PDU)

Les données de l'appel sont un flux de messages.
Chaque message est :

    octet 0       type
    octet 1       N : longueur des données (octets)
    octets 2..    données (N octets)
    dernier octet somme de contrôle

La somme de contrôle est choisie pour que la somme de tous les octets du
message, type, longueur et somme de contrôle compris, vaille 0 modulo
256.

Plusieurs messages peuvent partir dans un même paquet Data de ROSE, et
un récepteur doit traiter les données de l'appel comme un flux.

| Type | Nom | Données |
|---|---|---|
| 0 | set (inscription) | une fiche (5.4) |
| 1 | get (lecture) | 7 octets : indicatif AX.25 |
| 2 | réponse à get | une fiche |
| 3 | réponse | 1 octet : état |
| 4 | demande de vecteur | vecteur (5.5) |
| 5 | réponse de vecteur | vecteur |
| 6 | demande de liste | 4 octets nombre maximal, 4 octets drapeaux, 9 octets masque |
| 7 | réponse de liste | 4 octets position, 1 octet « suite à venir », une fiche |
| 8 | info | 4 octets masque |
| 9 | réponse d'info | 4 octets masque, 4 octets nombre de fiches, 4 octets taille |
| 10 | fin de transaction | aucune |
| 0x3A (`:`) | commande texte | texte, sans longueur ni somme de contrôle |

Les nombres sont sans signe, dans l'ordre du réseau (octet de poids fort
en premier).
Les dates sont des temps Unix sur 4 octets, sans signe : elles restent
valables jusqu'en 2106, et non 2038.
FPAC les lit dans un `time_t`, qui a 64 bits sur les systèmes actuels ;
sur un ancien système à `time_t` de 32 bits, la limite serait 2038.

Valeurs d'état de la réponse : 0 correct, 1 commande invalide, 2 erreur
d'inscription, 3 erreur de lecture.

La commande texte (type `:`) est une console pour l'opérateur et pour la
mise au point ; elle ne sert pas entre nœuds.

Entre deux nœuds, seuls les types 0, 3, 4, 5 et 10 sont utilisés.
Dans la capture : 33 028 set, 2 537 réponses, 1 088 demandes de vecteur,
1 090 réponses de vecteur et 305 fins de transaction.

### 5.4 Fiche

| Taille | Champ |
|---|---|
| 4 | date de la fiche : temps Unix (secondes depuis 1970, UTC) |
| 5 | adresse ROSE du nœud où se trouve la station (DCB) |
| 7 | indicatif de la station, codé AX.25 |
| 1 | nombre de digipeaters d (0 à 6) |
| 7 × d | digipeaters, codés AX.25 |
| 1 | 1 si la fiche est celle d'un nœud, sinon 0 |
| 1 | 1 si la fiche est effacée, sinon 0 |
| 1 + n | nom : longueur n, puis n octets ASCII (n ≤ 21) |
| 1 + n | ville : longueur n, puis n octets ASCII (n ≤ 21) |
| 1 + n | locator : longueur n, puis n octets ASCII (n ≤ 6) |

« Codé AX.25 » signifie 6 octets d'indicatif décalés d'un bit vers la
gauche, complétés par des espaces, puis l'octet de SSID, comme dans un
champ d'adresse AX.25.

Exemple tiré de la capture, un message set avec une fiche vide :

    00 16                 set, 22 octets de données
    6b 0f fb 7f           date
    20 80 17 55 20        adresse 2080175520
    8c 6c 84 ac a0 40 06  indicatif F6BVP-3
    00                    aucun digipeater
    00 00                 pas un nœud, pas effacée
    00 00 00              ni nom, ni ville, ni locator
    bc                    somme de contrôle

### 5.5 Vecteur et synchronisation

Pour trouver quelles fiches diffèrent, deux voisins comparent des
résumés de leurs bases, appelés vecteurs, au lieu d'envoyer toutes leurs
fiches.

Un vecteur contient :

| Taille | Champ |
|---|---|
| 2 | version : 0x0112 (0x0111 dans les FPAC plus anciens) |
| 4 | date de base : temps Unix |
| 2 | intervalle : secondes |
| 2 | graine |
| 2 × 16 | 16 sommes de contrôle, une par tranche de temps |

Les fiches sont triées par date, la plus récente en premier, et
réparties en 16 tranches de temps en remontant depuis la date de base :
la tranche 0 contient les fiches de moins d'un intervalle plus anciennes
que la date de base, et chaque tranche suivante couvre une période deux
fois plus longue que la précédente ; la tranche 15 contient toutes les
fiches plus anciennes.
La somme de contrôle d'une tranche est un CRC-16 (polynôme
x^16 + x^12 + x^5 + 1, bits pris du poids faible au poids fort, valeur
initiale 0xFFFF, résultat inversé) calculé sur la graine (2 octets, ordre
du réseau), puis, pour chaque fiche de la tranche dans l'ordre des
dates, sur sa date (4 octets, ordre du réseau) et sur son adresse ROSE
et son indicatif tels que Linux les range en mémoire (une
`struct full_sockaddr_rose`, 64 octets).

L'échange des vecteurs :

1. Un nœud envoie une demande de vecteur, avec une date de base tirée de
   ses propres fiches, un intervalle tel que ses fiches tiennent dans les
   16 tranches, une graine aléatoire, et ses 16 sommes de contrôle.
2. Le voisin calcule ses propres sommes avec la même date de base, le
   même intervalle et la même graine.
   Pour chaque tranche dont la somme diffère, il envoie toutes ses
   fiches de cette tranche (messages set).
   Il répond par une réponse de vecteur qui contient ses propres
   sommes.
3. Le premier nœud les compare aux siennes et envoie ses fiches des
   tranches qui diffèrent.
4. Un message de fin de transaction marque la fin des fiches envoyées.

Un échange de vecteurs a lieu à l'établissement de l'appel, puis toutes
les heures.
Une fiche qui change sur un nœud est aussi envoyée aussitôt à chaque
voisin.

### 5.6 Acceptation d'une fiche

Un nœud qui reçoit une fiche (message set) :

- garde celle qu'il a si elle est plus récente ;
- à date égale et contenu différent, garde la version dont la forme
  codée est la plus grande, pour que tous les nœuds retiennent la même ;
- ne laisse jamais un utilisateur modifier la fiche d'un nœud ;
- ignore une fiche effacée de plus de 14 jours ;
- ignore, venant d'un autre serveur, une fiche non effacée de plus de
  30 jours (version 0x0112).

Chaque message set reçoit en réponse un message de réponse.
Un nœud n'envoie pas les fiches qu'il ignorerait lui-même.

## Sources

- FPAC 4.2.3 : `route/fpacrtd.c` (annonce FPAC/1 et échange des
  routes), `lib/libwp.c` et `lib/wp.h` (messages des pages blanches),
  `wp/fpacwpd.c` et `wp/db.c` (serveur des pages blanches, vecteurs), et
  `doc/dynamic-routes.md`.
- Capture faite sur le nœud FPAC F6BVP-8, du 2 décembre 2026 11:01 UTC
  au 3 décembre 2026 11:01 UTC.
