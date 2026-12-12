# Fournisseur Spiel

[Spiel](https://project-spiel.org) est le nouveau cadre de synthèse vocale de
GNOME. Synthé3-ng y est disponible sous la forme d’un fournisseur D-Bus,
`synthe3-ng-spiel`, à côté du module Speech Dispatcher, qui reste inchangé.

**Testé avec succès le 12 décembre 2026** sous NixOS : avec l’outil `spiel` de
libspiel 1.0.1, puis dans Orca (branche main, compilé avec `-Dspiel=true`,
lancé par `orca --replace --speech-system=spiel`), voix Michel choisie dans
les préférences. Le support Spiel d’Orca reste expérimental en amont ; ni
libspiel ni un Orca avec Spiel ne sont encore fournis par nixpkgs.

## Construction et installation

```sh
nix develop --command make spiel     # nécessite GLib/GIO et libxml2
sudo make install-spiel PREFIX=/usr/local
```

`install-spiel` installe :

- `libexec/synthe3-ng/synthe3-ng-spiel` ;
- `share/dbus-1/services/org.synthe3ng.Speech.Provider.service`, pour que le bus
  de session démarre le fournisseur à la première demande.

Le paquet Nix (`nix build`) construit et installe les deux. Sous NixOS, le
fichier de service est trouvé si le paquet est dans `environment.systemPackages`
ou `home.packages`. Aucun démon ne tourne en permanence.

## Interface

- Nom sur le bus : `org.synthe3ng.Speech.Provider`, objet `/org/synthe3ng/Speech/Provider`,
  interface `org.freedesktop.Speech.Provider`.
- Une voix : `Michel`, identifiant `org.synthe3ng.Speech.Provider.Voice.Michel`,
  langues `fr` et `fr-FR`, format `audio/x-spiel,format=S16LE,channels=1,rate=22050`.
- Événements annoncés : mots, phrases et marques SSML (`EVENTS_WORD`,
  `EVENTS_SENTENCE`, `EVENTS_SSML_MARK`). Chacun est envoyé juste avant l’audio
  qu’il précède.
  - Un **mot** est délimité comme dans le moteur (espaces et fins de ligne), sans
    la ponctuation de bord : « Bonjour, » donne `Bonjour`.
  - Une **phrase** commence à son premier mot et va jusqu’à `.`, `!`, `?` ou `…`
    suivis d’un espace, d’une balise ou de la fin, guillemets et parenthèses
    fermants compris. Elle peut dépasser un morceau de 240 octets.
  - Les positions sont des **caractères** (et non des octets) dans le texte envoyé
    par le client, balises SSML comprises, fin exclue.

  Pour cela, la couche texte (`src/text.c`) retient pour chaque octet normalisé
  le caractère d’origine qui l’a produit (« œ » devient « oe » : deux octets, un
  caractère). Pour le SSML, `src/ssml.c` fait correspondre le texte extrait par
  libxml2 aux positions dans le SSML brut (balises, commentaires, CDATA, entités
  et fins de ligne XML) ; en cas de SSML mal formé, les positions suivent le texte
  débarrassé de ses balises.
- Vitesse et hauteur : Spiel envoie des multiplicateurs (1,0 = normal), convertis
  sur une échelle logarithmique vers l’échelle Speech Dispatcher : 0,5 → −100,
  1 → 0, 2 → +100. Au-delà, la valeur est bornée. On retrouve ensuite exactement
  la calibration du module Speech Dispatcher ; à 1,0 le PCM est identique bit pour
  bit au rendu par défaut du moteur.
- Volume normal, étendue d’intonation historique (Spiel ne transmet ni l’un ni
  l’autre), pas d’énoncé de la ponctuation : le client gère les symboles.
- SSML : même traitement que le module Speech Dispatcher (code partagé dans
  `src/ssml.c`) ; une déclaration `<?xml …?>` en tête est acceptée.

Les demandes sont rendues l’une après l’autre par un seul thread, le moteur étant
unique. Fermer le pipe côté client annule la demande en cours.

## Essais

`make test` lance `tests/test_spiel.py` si `make spiel` a été fait : un bus de
session privé, l’activation par fichier de service, les propriétés, les marques,
les positions des mots et des phrases (texte simple, SSML, SSML mal formé, phrase
de plus de 240 octets), l’annulation et l’égalité du PCM avec le moteur. `build/check_spiel` est un petit
client qui décode le flux :

```sh
./build/check_spiel -s '<speak>Avant <mark name="un"/> après.</speak>'
```

Le format du flux suit libspeechprovider 1.0 (en-tête `0.01`) sans en dépendre :
cette bibliothèque n’est empaquetée ni dans nixpkgs ni dans les grandes
distributions.
